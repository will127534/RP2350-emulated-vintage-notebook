/* Bluetooth LE mouse for the notebook (ble.h): NimBLE as the central, and our own small HID-over-GATT client.
 *
 * Order after a connection, all from the worker task: encrypt (first time: pair and bond, "Just Works", no code to type), find the
 * HID service, its characteristics and their descriptors, read the report map and work out where the buttons and X / Y sit
 * (hidmap.h), switch the input reports' notifications on. Reading before the link is encrypted would fail on most mice, which is
 * why this does not use ESP-IDF's esp_hid host: that one starts reading while pairing is still running.
 *
 * The paired mouse (address, name) is kept in NVS namespace "btmouse"; the keys are in NimBLE's own NVS store. While it is not
 * connected a connect request stays open with a low scan duty (30 ms in 200), so the Wi-Fi keeps most of the one radio.
 *
 * Bluetooth costs 46 KB of heap, which the picture converter also wants, and it makes the Wi-Fi sleep between beacons. So
 * the stack is started only when a mouse is paired (at power-on) or when the first search is asked for; without a mouse the modem
 * runs exactly as it did before.
 */
#include "ble.h"
#include "sdkconfig.h"

#if CONFIG_BT_NIMBLE_ENABLED
#include <stdio.h>
#include <string.h>
#include "net.h"
#include "hidmap.h"
#include "nvs.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

extern "C" void ble_store_config_init(void);

#define BLOG(...) printf(__VA_ARGS__)

static void (*cbChanged)(), (*cbScanDone)(), (*cbMouse)(int, int, int);

enum { EV_SYNC, EV_CONN, EV_CONNFAIL, EV_GONE, EV_SCANDONE, CMD_SCAN, CMD_PAIR, CMD_FORGET };
struct Ev { uint8_t t; uint16_t a; uint32_t gen; };
static QueueHandle_t evq;
static SemaphoreHandle_t opDone, encDone, lock;
static volatile int opStatus, encStatus;

static uint8_t ownType;
static volatile bool started, synced, scanning;
static uint32_t advSeen;               /* advertising reports heard in the last search, of any kind */
static volatile int conn = -1;                  /* connection handle */
static volatile uint8_t state = BT_NONE, why;
static uint32_t gen;                            /* counts connect requests: an answer to an older one is ignored */
static volatile bool pairing;                   /* the request now open is a pairing, not the saved mouse coming back */
static uint32_t retryAt;
static bool stale;                              /* the saved mouse has dropped our keys: no more tries until it is paired again */

struct Saved { ble_addr_t addr; char name[33]; };
static Saved saved, target;
static bool haveSaved;

struct Found { ble_addr_t addr; int8_t rssi; uint8_t hid, disc, kind; char name[33]; };
static Found found[12];
static int nfound, nlisted;
static uint8_t order[12];

/* what the connected mouse looks like */
struct Chr { uint16_t def, val, uuid; uint8_t props; };
struct Rep { uint16_t val, ccc, ref; uint8_t id, type; };
static Chr chrs[24];
static Rep reps[10], *curRep;
static int nchrs, nreps;
static uint16_t svcStart, svcEnd, mapHandle;
static volatile uint16_t mouseHandle, btnHandle;        /* the reports with X / Y and with the buttons: often one and the same */
static volatile uint8_t curButtons;
static uint32_t btnReports;
static MouseMap map;
static uint8_t rd[512];
static int rdLen;
static uint32_t reports;

static void post(uint8_t t, uint16_t a = 0, uint32_t g = 0)
{
  Ev e = { t, a, g };
  xQueueSend(evq, &e, 0);
}

static void changed() { if (cbChanged) cbChanged(); }

/* ---------------------------------------------------------------- the saved mouse */
static void savedLoad()
{
  nvs_handle_t h;
  size_t n = sizeof saved;
  haveSaved = false;
  if (nvs_open("btmouse", NVS_READONLY, &h) != ESP_OK) return;
  haveSaved = nvs_get_blob(h, "dev", &saved, &n) == ESP_OK && n == sizeof saved;
  saved.name[32] = 0;
  nvs_close(h);
}

static void savedStore(bool keep)
{
  nvs_handle_t h;
  if (nvs_open("btmouse", NVS_READWRITE, &h) != ESP_OK) return;
  if (keep) nvs_set_blob(h, "dev", &saved, sizeof saved); else nvs_erase_key(h, "dev");
  nvs_commit(h);
  nvs_close(h);
  haveSaved = keep;
}

/* ---------------------------------------------------------------- connection events (host task) */
static int onGap(struct ble_gap_event *e, void *arg)
{
  uint32_t g = (uint32_t)(uintptr_t)arg;
  switch (e->type) {
  case BLE_GAP_EVENT_CONNECT:
    if (e->connect.status == 0) {
      xSemaphoreTake(encDone, 0);
      encStatus = -1;
      conn = e->connect.conn_handle;
      post(EV_CONN, e->connect.conn_handle, g);
    } else post(EV_CONNFAIL, (uint16_t)e->connect.status, g);
    return 0;
  case BLE_GAP_EVENT_DISCONNECT:
    BLOG("[bt] disconnected, reason 0x%x\n", e->disconnect.reason);
    conn = -1;
    mouseHandle = btnHandle = 0;
    curButtons = 0;
    if (encStatus == -1) encStatus = BLE_HS_ENOTCONN;
    xSemaphoreGive(encDone);
    post(EV_GONE, (uint16_t)e->disconnect.reason);
    return 0;
  case BLE_GAP_EVENT_ENC_CHANGE:
    encStatus = e->enc_change.status;
    xSemaphoreGive(encDone);
    return 0;
  case BLE_GAP_EVENT_REPEAT_PAIRING: {         /* the device wants to pair although we hold keys for it */
    struct ble_gap_conn_desc d;
    /* Only while the person at the Mac asked to pair. Otherwise anything that borrows the mouse's address could pair itself in
     * without a word and steer the pointer. */
    if (!pairing) { BLOG("[bt] the mouse asks to pair again: use Find and Pair\n"); return BLE_GAP_REPEAT_PAIRING_IGNORE; }
    if (ble_gap_conn_find(e->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
    return BLE_GAP_REPEAT_PAIRING_RETRY; }
  case BLE_GAP_EVENT_PASSKEY_ACTION:
    if (e->passkey.params.action == BLE_SM_IOACT_NUMCMP) {
      struct ble_sm_io io = {};
      io.action = BLE_SM_IOACT_NUMCMP;
      io.numcmp_accept = 1;
      ble_sm_inject_io(e->passkey.conn_handle, &io);
    }
    return 0;
  case BLE_GAP_EVENT_NOTIFY_RX:
    if (map.ok && (e->notify_rx.attr_handle == mouseHandle || e->notify_rx.attr_handle == btnHandle)) {
      uint8_t r[32];
      int n = OS_MBUF_PKTLEN(e->notify_rx.om), dx = 0, dy = 0;
      if (n > (int)sizeof r) n = sizeof r;
      os_mbuf_copydata(e->notify_rx.om, 0, n, r);
      if (e->notify_rx.attr_handle == btnHandle) { curButtons = (uint8_t)hidDecodeButtons(map, r, n); btnReports++; }
      if (e->notify_rx.attr_handle == mouseHandle) { hidDecodeMove(map, r, n, &dx, &dy); reports++; }
      if (cbMouse) cbMouse(curButtons, dx, dy);
    }
    return 0;
  default:
    return 0;                                   /* connection parameter requests from the mouse: accepted */
  }
}

/* ---------------------------------------------------------------- GATT steps: the worker starts one and waits for its callback */
static void opStart() { xSemaphoreTake(opDone, 0); opStatus = 0; }
static bool opWait() { return xSemaphoreTake(opDone, pdMS_TO_TICKS(35000)) == pdTRUE && opStatus == 0; }
static void opEnd(const struct ble_gatt_error *er) { opStatus = er->status == BLE_HS_EDONE ? 0 : er->status; xSemaphoreGive(opDone); }

static int onSvc(uint16_t, const struct ble_gatt_error *er, const struct ble_gatt_svc *s, void *)
{
  if (er->status == 0) { if (!svcStart) { svcStart = s->start_handle; svcEnd = s->end_handle; } }
  else opEnd(er);
  return 0;
}

static int onChr(uint16_t, const struct ble_gatt_error *er, const struct ble_gatt_chr *c, void *)
{
  if (er->status == 0) {
    if (nchrs < (int)(sizeof chrs / sizeof chrs[0])) chrs[nchrs++] = { c->def_handle, c->val_handle, ble_uuid_u16(&c->uuid.u), c->properties };
  } else opEnd(er);
  return 0;
}

static int onDsc(uint16_t, const struct ble_gatt_error *er, uint16_t, const struct ble_gatt_dsc *d, void *)
{
  if (er->status == 0) {
    uint16_t u = ble_uuid_u16(&d->uuid.u);
    if (u == 0x2902) curRep->ccc = d->handle; else if (u == 0x2908) curRep->ref = d->handle;
  } else opEnd(er);
  return 0;
}

static int onReadLong(uint16_t, const struct ble_gatt_error *er, struct ble_gatt_attr *a, void *)
{
  if (er->status == 0 && a) {
    int n = OS_MBUF_PKTLEN(a->om);
    if (a->offset + n <= (int)sizeof rd) { os_mbuf_copydata(a->om, 0, n, rd + a->offset); if (a->offset + n > rdLen) rdLen = a->offset + n; }
  } else opEnd(er);
  return 0;
}

static int onReadOnce(uint16_t, const struct ble_gatt_error *er, struct ble_gatt_attr *a, void *)
{
  if (er->status == 0 && a) {
    int n = OS_MBUF_PKTLEN(a->om);
    if (n > (int)sizeof rd) n = sizeof rd;
    os_mbuf_copydata(a->om, 0, n, rd);
    rdLen = n;
  }
  opStatus = er->status;
  xSemaphoreGive(opDone);
  return 0;
}

static int onWrite(uint16_t, const struct ble_gatt_error *er, struct ble_gatt_attr *, void *)
{
  opStatus = er->status;
  xSemaphoreGive(opDone);
  return 0;
}

static bool giveUp(uint16_t h, uint8_t w, const char *what, int code)
{
  BLOG("[bt] %s (%d)\n", what, code);
  if (conn == h) ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
  if (pairing) { state = BT_FAILED; why = w; ble_store_util_delete_peer(&target.addr); }
  else state = haveSaved ? BT_LOOKING : BT_NONE;
  retryAt = ms_now() + 5000;
  return false;
}

static bool setup(uint16_t h)
{
  uint32_t t0 = ms_now();
  struct ble_gap_conn_desc d;
  int rc = ble_gap_security_initiate(h);
  if (rc && rc != BLE_HS_EALREADY) return giveUp(h, BT_WHY_REFUSED, "cannot start encryption", rc);
  if (xSemaphoreTake(encDone, pdMS_TO_TICKS(pairing ? 30000 : 8000)) != pdTRUE || encStatus != 0) {
    bool forgotten = !pairing && encStatus == BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING);
    giveUp(h, BT_WHY_REFUSED, pairing ? "pairing refused" : "the mouse no longer accepts our keys", encStatus);
    if (forgotten) { stale = true; state = BT_FAILED; why = BT_WHY_FORGOTTEN; }      /* not paired again behind the person's back: see sdkconfig.defaults */
    return false;
  }
  if (ble_gap_conn_find(h, &d) || !d.sec_state.encrypted) return giveUp(h, BT_WHY_REFUSED, "link not encrypted", 0);
  uint32_t t1 = ms_now();

  ble_uuid16_t hid = BLE_UUID16_INIT(0x1812);
  svcStart = svcEnd = 0;
  opStart();
  if (ble_gattc_disc_svc_by_uuid(h, &hid.u, onSvc, nullptr) || !opWait() || !svcStart) return giveUp(h, BT_WHY_NOT_A_MOUSE, "no HID service", opStatus);
  nchrs = 0;
  opStart();
  if (ble_gattc_disc_all_chrs(h, svcStart, svcEnd, onChr, nullptr) || !opWait()) return giveUp(h, BT_WHY_NOT_A_MOUSE, "characteristics", opStatus);

  nreps = 0;
  mapHandle = 0;
  for (int i = 0; i < nchrs; i++) {
    if (chrs[i].uuid == 0x2A4B) mapHandle = chrs[i].val;
    if (chrs[i].uuid != 0x2A4D || !(chrs[i].props & BLE_GATT_CHR_PROP_NOTIFY) || nreps >= (int)(sizeof reps / sizeof reps[0])) continue;
    uint16_t end = i + 1 < nchrs ? chrs[i + 1].def - 1 : svcEnd;
    curRep = &reps[nreps];
    *curRep = { chrs[i].val, 0, 0, 0, 1 };
    if (end > chrs[i].val) {
      opStart();
      if (ble_gattc_disc_all_dscs(h, chrs[i].val, end, onDsc, nullptr) || !opWait()) return giveUp(h, BT_WHY_NOT_A_MOUSE, "descriptors", opStatus);
    }
    if (curRep->ref) {                          /* report reference: ID, type (1 input) */
      opStart();
      rdLen = 0;
      if (ble_gattc_read(h, curRep->ref, onReadOnce, nullptr) || !opWait() || rdLen < 2) return giveUp(h, BT_WHY_NOT_A_MOUSE, "report reference", opStatus);
      curRep->id = rd[0];
      curRep->type = rd[1];
    }
    nreps++;
  }
  if (!mapHandle) return giveUp(h, BT_WHY_NOT_A_MOUSE, "no report map", 0);
  opStart();
  rdLen = 0;
  if (ble_gattc_read_long(h, mapHandle, 0, onReadLong, nullptr) || !opWait() || !rdLen) return giveUp(h, BT_WHY_NOT_A_MOUSE, "report map", opStatus);
  if (!hidParseMouse(rd, rdLen, &map)) return giveUp(h, BT_WHY_NOT_A_MOUSE, "no mouse report in the map", rdLen);

  Rep *m = nullptr, *bt = nullptr;
  int inputs = 0;
  for (int i = 0; i < nreps; i++) {
    if (reps[i].type != 1) continue;
    inputs++;
    if (reps[i].id == map.id && !m) m = &reps[i];
    if (reps[i].id == map.bid && !bt) bt = &reps[i];
  }
  if (!m && inputs == 1) for (int i = 0; i < nreps; i++) if (reps[i].type == 1) m = bt = &reps[i];
  if (!m || !m->ccc) return giveUp(h, BT_WHY_NOT_A_MOUSE, "no input report to listen to", map.id);
  if (bt && !bt->ccc) bt = nullptr;
  static const uint8_t on[2] = { 1, 0 };
  for (int i = 0; i < nreps; i++) {             /* all input reports: some mice stay silent until every one is switched on */
    if (reps[i].type != 1 || !reps[i].ccc) continue;
    opStart();
    if (ble_gattc_write_flat(h, reps[i].ccc, on, 2, onWrite, nullptr) || !opWait()) {
      if (&reps[i] == m) return giveUp(h, BT_WHY_NOT_A_MOUSE, "notifications refused", opStatus);
    }
  }
  curButtons = 0;
  btnHandle = bt && map.btnN ? bt->val : 0;
  mouseHandle = m->val;

  if (pairing) {                                /* keep it under the address its keys are stored under; drop any mouse paired before */
    ble_addr_t peers[4];
    int n = 0;
    if (ble_gap_conn_find(h, &d) == 0) target.addr = d.peer_id_addr;
    ble_store_util_bonded_peers(peers, &n, 4);
    for (int i = 0; i < n; i++) if (ble_addr_cmp(&peers[i], &target.addr)) ble_store_util_delete_peer(&peers[i]);
    saved = target;
    savedStore(true);
    stale = false;
  }
  BLOG("[bt] mouse ready: %s, movement in report %u (x %u bits at %u, y %u bits at %u), %u buttons in report %u at bit %u%s; encrypted in %u ms, read in %u ms\n",
       saved.name, map.id, map.xBits, map.xOff, map.yBits, map.yOff, map.btnN, map.bid, map.btnOff, btnHandle ? "" : " - NO BUTTONS FOUND", (unsigned)(t1 - t0),
       (unsigned)(ms_now() - t1));
  return true;
}

/* ---------------------------------------------------------------- scanning (host task) */
static int onScan(struct ble_gap_event *e, void *)
{
  if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) { post(EV_SCANDONE); return 0; }
  if (e->type != BLE_GAP_EVENT_DISC) return 0;
  advSeen++;
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, e->disc.data, e->disc.length_data)) return 0;
  bool hid = f.appearance_is_present && f.appearance >= 0x03C0 && f.appearance <= 0x03C4;
  for (int i = 0; i < f.num_uuids16; i++) if (ble_uuid_u16(&f.uuids16[i].u) == 0x1812) hid = true;
  xSemaphoreTake(lock, portMAX_DELAY);
  Found *x = nullptr;
  for (int i = 0; i < nfound && !x; i++) if (!ble_addr_cmp(&found[i].addr, &e->disc.addr)) x = &found[i];
  if (!x && hid && nfound < (int)(sizeof found / sizeof found[0])) {
    x = &found[nfound++];
    memset(x, 0, sizeof *x);
    x->addr = e->disc.addr;
  }
  if (x) {
    x->rssi = e->disc.rssi;
    if (hid) x->hid = 1;
    if (e->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND) x->disc = (f.flags & (BLE_HS_ADV_F_DISC_LTD | BLE_HS_ADV_F_DISC_GEN)) != 0;
    if (f.appearance_is_present) x->kind = f.appearance == 0x03C2 ? 1 : f.appearance == 0x03C1 ? 2 : 0;
    if (f.name && f.name_len) {
      int n = f.name_len > 32 ? 32 : f.name_len;
      for (int i = 0; i < n; i++) x->name[i] = f.name[i] >= 32 && f.name[i] < 127 ? (char)f.name[i] : '?';
      x->name[n] = 0;
    }
  }
  xSemaphoreGive(lock);
  return 0;
}

/* ---------------------------------------------------------------- starting the stack */
static TaskHandle_t workerH, hostH;
static void onSync()                             /* host task */
{
  hostH = xTaskGetCurrentTaskHandle();
  if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &ownType)) { BLOG("[bt] no address\n"); return; }
  synced = true;
  post(EV_SYNC);
}
static void onReset(int reason) { BLOG("[bt] host reset, reason %d\n", reason); synced = false; conn = -1; mouseHandle = btnHandle = 0; curButtons = 0; }
static void hostTask(void *) { nimble_port_run(); nimble_port_freertos_deinit(); }

static void worker(void *);

static void stackStart()
{
  if (started) return;
  started = true;
  xTaskCreate(worker, "ble", 4608, nullptr, 6, &workerH);
  uint32_t before = esp_get_free_heap_size();
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);           /* with Bluetooth on the same radio the Wi-Fi has to sleep between beacons (ESP-IDF stops otherwise) */
  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) { BLOG("[bt] start failed: %s\n", esp_err_to_name(e)); return; }
  ble_hs_cfg.sync_cb = onSync;
  ble_hs_cfg.reset_cb = onReset;
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;     /* a mouse has no keys to type a code on: "Just Works" pairing */
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_store_config_init();
  nimble_port_freertos_init(hostTask);
  BLOG("[bt] started, took %u bytes of heap\n", (unsigned)(before - esp_get_free_heap_size()));
}

/* ---------------------------------------------------------------- the worker */
static void connParams(struct ble_gap_conn_params *p, bool eager)
{
  memset(p, 0, sizeof *p);
  p->scan_itvl = eager ? 96 : 320;              /* 0.625 ms units: 30 ms in every 60 while pairing, in every 200 while waiting */
  p->scan_window = 48;
  p->itvl_min = 6;                              /* 7.5 .. 15 ms; the mouse asks for what it wants afterwards */
  p->itvl_max = 12;
  p->supervision_timeout = 400;                 /* 4 s */
}

static void stopConnecting()
{
  if (!ble_gap_conn_active()) return;
  gen++;
  ble_gap_conn_cancel();
  for (int i = 0; i < 100 && ble_gap_conn_active(); i++) wait_ms(10);
}

static void dropLink()
{
  int h = conn;
  if (h < 0) return;
  ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
  for (int i = 0; i < 300 && conn >= 0; i++) wait_ms(10);
}

static void worker(void *)
{
  for (;;) {
    Ev e;
    if (xQueueReceive(evq, &e, pdMS_TO_TICKS(500)) != pdTRUE) {
      /* the saved mouse is not here: keep a connect request open for the moment it wakes up */
      if (synced && haveSaved && !stale && conn < 0 && !scanning && !pairing && !ble_gap_conn_active() && (int32_t)(ms_now() - retryAt) >= 0) {
        struct ble_gap_conn_params p;
        connParams(&p, false);
        gen++;
        int rc = ble_gap_connect(ownType, &saved.addr, BLE_HS_FOREVER, &p, onGap, (void *)(uintptr_t)gen);
        if (rc) { BLOG("[bt] cannot wait for the mouse (%d)\n", rc); retryAt = ms_now() + 5000; }
      }
      continue;
    }
    switch (e.t) {
    case EV_SYNC:
      state = haveSaved ? BT_LOOKING : BT_NONE;
      BLOG("[bt] ready, %s%s\n", haveSaved ? "paired with " : "no mouse paired", haveSaved ? saved.name : "");
      changed();
      break;
    case EV_CONN: {
      if (conn != e.a) break;                   /* gone again already */
      if (!(pairing && e.gen == gen)) pairing = false;
      state = BT_BUSY;
      changed();
      bool ok = setup(e.a);
      if (ok) { state = BT_CONNECTED; why = BT_WHY_NONE; }
      pairing = false;
      changed();
      break; }
    case EV_CONNFAIL:
      if (e.gen != gen) break;
      if (pairing) { BLOG("[bt] no answer (%u)\n", e.a); pairing = false; state = BT_FAILED; why = BT_WHY_NO_ANSWER; changed(); }
      retryAt = ms_now() + 1000;
      break;
    case EV_GONE:
      if (state == BT_CONNECTED || state == BT_BUSY) { state = haveSaved ? BT_LOOKING : BT_NONE; changed(); }
      if ((int32_t)(ms_now() - retryAt) >= 0) retryAt = ms_now() + 300;
      break;
    case EV_SCANDONE:
      scanning = false;
      if (cbScanDone) cbScanDone();
      break;
    case CMD_SCAN: {
      if (scanning) break;
      for (int i = 0; i < 300 && !synced; i++) wait_ms(10);        /* the stack may have been started for this search */
      if (!synced) { post(EV_SCANDONE); break; }
      struct ble_gap_disc_params dp = {};
      advSeen = 0;
      stopConnecting();
      xSemaphoreTake(lock, portMAX_DELAY);
      nfound = nlisted = 0;
      xSemaphoreGive(lock);
      dp.itvl = 96;                             /* active, 30 ms in every 60: names come in scan responses */
      dp.window = 48;
      int rc = ble_gap_disc(ownType, 6000, &dp, onScan, nullptr);
      if (rc) { BLOG("[bt] cannot scan (%d)\n", rc); post(EV_SCANDONE); } else scanning = true;
      break; }
    case CMD_PAIR: {
      bool valid;
      if (!synced) break;
      xSemaphoreTake(lock, portMAX_DELAY);
      valid = e.a < nlisted;
      if (valid) { target.addr = found[order[e.a]].addr; strlcpy(target.name, found[order[e.a]].name[0] ? found[order[e.a]].name : "Mouse", sizeof target.name); }
      xSemaphoreGive(lock);
      if (!valid) break;
      if (scanning) { ble_gap_disc_cancel(); scanning = false; }
      stopConnecting();
      dropLink();
      struct ble_gap_conn_params p;
      connParams(&p, true);
      ble_store_util_delete_peer(&target.addr);         /* old keys for this address would be tried first; a mouse put back into pairing mode has dropped them */
      pairing = true;
      gen++;
      state = BT_BUSY;
      why = BT_WHY_NONE;
      changed();
      int rc = ble_gap_connect(ownType, &target.addr, 10000, &p, onGap, (void *)(uintptr_t)gen);
      if (rc) { BLOG("[bt] cannot connect (%d)\n", rc); pairing = false; state = BT_FAILED; why = BT_WHY_NO_ANSWER; changed(); }
      break; }
    case CMD_FORGET:
      if (!synced) break;
      if (scanning) { ble_gap_disc_cancel(); scanning = false; }
      stopConnecting();
      savedStore(false);
      dropLink();
      ble_store_clear();
      pairing = false;
      stale = false;
      state = BT_NONE;
      why = BT_WHY_NONE;
      BLOG("[bt] mouse forgotten\n");
      changed();
      break;
    }
  }
}


/* ---------------------------------------------------------------- */
void ble_start(void (*chg)(), void (*scanDone)(), void (*mouse)(int, int, int))
{
  cbChanged = chg; cbScanDone = scanDone; cbMouse = mouse;
  evq = xQueueCreate(8, sizeof(Ev));
  opDone = xSemaphoreCreateBinary();
  encDone = xSemaphoreCreateBinary();
  lock = xSemaphoreCreateMutex();
  savedLoad();
  if (haveSaved) stackStart(); else { BLOG("[bt] no mouse paired: Bluetooth stays off until a search\n"); changed(); }
}

void ble_status(BleStatus *o)
{
  memset(o, 0, sizeof *o);
  o->state = state;
  o->why = why;
  int h = conn;
  int8_t r = 0;
  if (state == BT_CONNECTED && h >= 0 && ble_gap_conn_rssi(h, &r) == 0) o->rssi = r;
  bool mine = state == BT_BUSY ? !pairing : state != BT_FAILED || why == BT_WHY_FORGOTTEN;
  if (mine ? haveSaved : true) strlcpy(o->name, mine ? saved.name : target.name, sizeof o->name);
}

void ble_scan() { stackStart(); post(CMD_SCAN); }
void ble_pair(int index) { if (started && index >= 0) post(CMD_PAIR, (uint16_t)index); }
void ble_forget() { if (started) post(CMD_FORGET); }

int ble_found(BleDev *out, int max)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  nlisted = 0;
  for (int i = 0; i < nfound; i++) {            /* in pairing mode, HID, not a keyboard; strongest first */
    if (!found[i].hid || !found[i].disc || found[i].kind == 2) continue;
    int k = nlisted++;
    while (k > 0 && found[order[k - 1]].rssi < found[i].rssi) { order[k] = order[k - 1]; k--; }
    order[k] = i;
  }
  int n = nlisted < max ? nlisted : max;
  for (int i = 0; i < n; i++) {
    const Found &f = found[order[i]];
    strlcpy(out[i].name, f.name[0] ? f.name : "(no name)", sizeof out[i].name);
    out[i].rssi = f.rssi;
    out[i].kind = f.kind;
  }
  xSemaphoreGive(lock);
  return n;
}

void ble_dump()
{
  BleStatus s;
  ble_status(&s);
  BLOG("[bt] started %d state %u why %u conn %d rssi %d name '%s' saved %d reports %u scanning %d free %u\n", (int)started, s.state, s.why, (int)conn, s.rssi, s.name, haveSaved, (unsigned)reports,
       scanning, (unsigned)esp_get_free_heap_size());
  BLOG("[bt] last search heard %u advertising reports, HID devices %d:", (unsigned)advSeen, nfound);
  for (int i = 0; i < nfound; i++) BLOG(" [%s %d dB hid %u pairing %u kind %u]", found[i].name, found[i].rssi, found[i].hid, found[i].disc, found[i].kind);
  BLOG("\n");
  if (mouseHandle) {
    BLOG("[bt] movement: report %u on handle %u, x %u at %u, y %u at %u, %u reports. Buttons: report %u on handle %u, %u at bit %u, %u reports, now 0x%02x. %d input reports; map %d bytes:",
         map.id, mouseHandle, map.xBits, map.xOff, map.yBits, map.yOff, (unsigned)reports, map.bid, btnHandle, map.btnN, map.btnOff, (unsigned)btnReports, curButtons, nreps, rdLen);
    for (int i = 0; i < rdLen; i++) BLOG(" %02x", rd[i]);
    BLOG("\n");
  }
}

void ble_stacks()
{
  BLOG(", ble %u, bt host %u\n", workerH ? (unsigned)uxTaskGetStackHighWaterMark(workerH) : 0, hostH ? (unsigned)uxTaskGetStackHighWaterMark(hostH) : 0);
}

#else   /* Bluetooth not built in (bench build) */
void ble_stacks() {}
void ble_start(void (*)(), void (*)(), void (*)(int, int, int)) {}
void ble_status(BleStatus *o) { *o = {}; }
void ble_scan() {}
int ble_found(BleDev *, int) { return 0; }
void ble_pair(int) {}
void ble_forget() {}
void ble_dump() {}
#endif
