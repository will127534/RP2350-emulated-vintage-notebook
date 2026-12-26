/* setup.c: see setup.h. The frames are those of the Mac firmware's settings_service.c; wifi_link.c sends and receives them. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "wifi_link.h"
#include "setup.h"

struct setup_stat setup_stat;
#define S setup_stat
#if INPUT
extern volatile uint32_t input_hush;		/* ../input/input.c */
#endif

/* ---- the mailbox: `state' says whose it is. 1: core 0's, else core 1's */
static uint8_t req[104], rep[104];		/* the longest: join, 1 + 1 + 32 + 1 + 64 + 1; the state, 58 */
static uint32_t req_n, rep_n, rep_i;
static volatile uint32_t state;			/* 0 nothing, 1 asked, 2 answered */

uint8_t setup_in(int port)
{
	if (port & 1) { __dmb(); return state == 2 && rep_i < rep_n ? rep[rep_i++] : 0; }
	return state;
}
void setup_out(int port, uint8_t v)
{
	if (state == 1) return;
	if (port & 1) { if (req_n < sizeof req) req[req_n++] = v; else req_n = sizeof req + 1; return; }
	if (v == 0) { memset(req, 0, sizeof req); req_n = 0; state = 0; }
	else if (v == 1) { rep_i = 0; __dmb(); state = 1; }
}

/* ---- core 0 */
static struct wifi_link_state *const w = &wifi_link_state;
static uint64_t now;
struct talk { uint64_t heard, asked, since; uint32_t seq; bool open; };	/* open: asked and not answered since then */
static struct talk wifi, bt;
static uint32_t doing, doing_bt, end_search, end_join, end_find;
static uint64_t doing_at, doing_bt_at;
static uint8_t join_name[32], join_len;
static bool pair_seen;
/* The ESP32 answers 'S', 'J' and 'F' with one 's' each, in their order. While a download fills the line an answer may come seconds late, so a join waits until none is on its way:
 * then the next one is its own. pend[] holds the join's frame meanwhile (3 s at most). */
extern uint32_t wifi_link_asked;		/* wifi_link.c */
static uint32_t lost;				/* questions that will not be answered any more */
static int32_t on_way(void) { return (int32_t)(wifi_link_asked - w->status_seq - lost); }
static uint8_t pend[104]; static uint32_t pend_n;
static uint64_t hush_at;

static void begin(uint32_t what) { doing = S.doing = what; doing_at = now; }
static void begin_bt(uint32_t what) { doing_bt = S.doing_bt = what; doing_bt_at = now; }
bool setup_quiet(void) { return doing != SU_IDLE; }

static bool send(const uint8_t *p, uint32_t n) { if (wifi_link_send(p, n)) return true; S.refused++; return false; }
static void ask(struct talk *t, const uint8_t *p, uint32_t n)
{
	if (doing || now - t->asked < (t->open ? 3000000 : 1000000)) return;
	t->asked = now;
	if (!t->open) { t->open = true; t->since = now; }
	wifi_link_send(p, n);			/* not taken: then nobody reads at the other end, and it counts as unanswered */
}
static uint8_t heard(const struct talk *t, bool busy)
{
	if (!t->seq) return now > 8000000 && !busy ? 0 : 2;	/* the ESP32 needs 1 to 2 s after power-on; it is asked every 5 s in any case */
	if (busy) return 1;
	return now - t->heard < 12000000 && !(t->open && now - t->since > 4000000);
}

static uint32_t name(uint8_t *p, const char *s, uint32_t n)	/* length and 32 bytes */
{
	if (n > 32) n = 32;
	memset(p, 0, 33);
	p[0] = n; memcpy(p + 1, s, n);
	return 33;
}
static uint32_t serve(uint32_t n)		/* rep[0..1] are set; returns the answer's length */
{
	static const uint8_t f_s[] = { 'S' }, f_c[] = { 'C' }, f_f[] = { 'F' }, f_bs[] = { 'B', 's' }, f_bc[] = { 'B', 'c' }, f_bf[] = { 'B', 'f' };
	uint8_t *p = rep + 2;
	uint32_t i = req[1], a, b;
	rep[1] = 3;
	switch (req[0]) {
	case 0:
		memcpy(p, "VNB1", 4); p[4] = WIFI_LINK_NETS; p[5] = WIFI_LINK_BT_DEVS;
		rep[1] = 0;
		return 8;
	case 1:
		ask(&wifi, f_s, 1);
		ask(&bt, f_bs, 2);
		*p++ = heard(&wifi, doing != SU_IDLE); *p++ = w->status; *p++ = w->rssi;
		memcpy(p, w->ip, 4); p += 4;
		*p++ = doing; *p++ = end_search; *p++ = end_join;
		p += name(p, w->ssid, w->ssid_len);
		*p++ = heard(&bt, doing != SU_IDLE); *p++ = w->bt_state; *p++ = w->bt_why; *p++ = w->bt_rssi;
		*p++ = doing_bt; *p++ = end_find;
		p += name(p, w->bt_name, w->bt_name_len);
		rep[1] = 0;
		return p - rep;
	case 2:
		if (doing) { rep[1] = 2; return 2; }
		if (!send(f_c, 1)) break;
		w->scanning = 1; w->scan_count = 0; memset(w->net, 0, sizeof w->net);
		S.searches++; end_search = S.end_search = SU_END_NONE; begin(SU_SEARCH);
		rep[1] = 0;
		return 2;
	case 3:
		p[0] = w->scanning ? 0 : w->scan_count;
		rep[1] = 0;
		if (n < 2 || i >= p[0]) return 3;
		p[1] = w->net[i].rssi; p[2] = w->net[i].open;
		name(p + 3, w->net[i].ssid, w->net[i].len);
		return 5 + 33;
	case 4:
		a = i;
		if (n < 4 || a < 1 || a > 32 || 2 + a >= n) return 2;
		b = req[2 + a];
		if (b > 64 || 3 + a + b != n) return 2;
		if (doing) { rep[1] = 2; return 2; }
		req[0] = 'J';				/* the rest is the frame already */
		memcpy(pend, req, n); pend_n = n;
		join_len = a; memcpy(join_name, req + 2, a);
		S.joins++; end_join = S.end_join = SU_END_NONE; begin(SU_JOIN);
		rep[1] = 0;
		return 2;
	case 5:
		if (doing) { rep[1] = 2; return 2; }
		pend[0] = f_f[0]; pend_n = 1;
		S.forgets++; begin(SU_FORGET); end_join = S.end_join = SU_END_NONE;
		rep[1] = 0;
		return 2;
	case 6:
		if (doing || doing_bt) { rep[1] = 2; return 2; }
		if (!send(f_bc, 2)) break;
		w->bt_scanning = 1; w->bt_count = 0;
		S.finds++; end_find = S.end_find = SU_END_NONE; begin_bt(SU_SEARCH);
		rep[1] = 0;
		return 2;
	case 7:
		p[0] = w->bt_scanning ? 0 : w->bt_count;
		rep[1] = 0;
		if (n < 2 || i >= p[0]) return 3;
		p[1] = w->bt_dev[i].rssi; p[2] = w->bt_dev[i].kind;
		name(p + 3, w->bt_dev[i].name, w->bt_dev[i].len);
		return 5 + 33;
	case 8: {
		uint8_t f[3] = { 'B', 'p', (uint8_t)i };
		if (n < 2 || i >= w->bt_count) return 2;
		if (doing || doing_bt) { rep[1] = 2; return 2; }
		if (!send(f, 3)) break;
		S.pairs++; pair_seen = false; begin_bt(SU_PAIR);
		rep[1] = 0;
		return 2; }
	case 9:
		if (doing || doing_bt) { rep[1] = 2; return 2; }
		if (!send(f_bf, 2)) break;
		S.mouse_forgets++; begin_bt(SU_FORGET);
		rep[1] = 0;
		return 2;
	case 10:
#if INPUT
		input_hush = i == 1; hush_at = now;
#endif
		rep[1] = 0;
		return 2;
	default:
		return 2;
	}
	rep[1] = 1;
	return 2;
}

static void wifi_moves(bool fresh)		/* a search, a join, a forget: over when the ESP32 says so, or when it has said nothing for too long */
{
	uint64_t t = now - doing_at;
	if (pend_n) {
		if (on_way() > 0 && t < 3000000) return;
		lost = wifi_link_asked - w->status_seq;
		if (!send(pend, pend_n) && t < 6000000) return;	/* no room in the link: again in the next round */
		memset(pend, 0, sizeof pend); pend_n = 0;
		doing_at = now;
		return;
	}
	if (doing == SU_SEARCH) {
		if (!w->scanning) end_search = SU_END_OK;
		else if (t > 20000000) { end_search = SU_END_SILENT; w->scanning = 0; w->scan_count = 0; }
		else return;
		S.networks = w->scan_count;
	} else if (doing == SU_JOIN) {
		if (fresh && on_way() <= 0)	/* one status when it has succeeded or given up, 0.4 to 15.5 s later */
			end_join = w->status == 3 ? w->ssid_len == join_len && !memcmp(w->ssid, join_name, join_len) ? SU_END_OK : SU_END_FAILED :
				w->status == 4 ? SU_END_PASSWORD : w->status == 1 ? SU_END_NOT_FOUND : SU_END_FAILED;
		else if (t > 25000000) end_join = SU_END_SILENT;
		else return;
	} else if (!(fresh && on_way() <= 0) && t < 6000000) return;
	S.end_search = end_search; S.end_join = end_join;
	begin(SU_IDLE);
	wifi.open = false; wifi.asked = bt.asked = now;	/* asked again in a second */
	bt.open = false;
}
static void bt_moves(void)
{
	uint64_t t = now - doing_bt_at;
	if (doing_bt == SU_SEARCH) {
		if (!w->bt_scanning) end_find = SU_END_OK;
		else if (t > 14000000) { end_find = SU_END_SILENT; w->bt_scanning = 0; w->bt_count = 0; }
		else return;
		S.end_find = end_find; S.mice = w->bt_count;
	} else if (doing_bt == SU_PAIR) {
		/* Until the ESP32 has let go of the old mouse it still tells that one's state; and it says "not here" once on the way */
		if (w->bt_state == 2) pair_seen = true;
		if (!((w->bt_state == 3 || w->bt_state == 4) && (pair_seen || t > 6000000)) && t < 50000000) return;
	} else if (w->bt_state != 0 && t < 6000000) return;
	begin_bt(SU_IDLE);
}
void setup_poll(void)
{
	bool fresh;
	now = time_us_64();
	fresh = w->status_seq != wifi.seq;
	if (fresh) { wifi.seq = w->status_seq; wifi.heard = now; wifi.open = false; }
	if (w->bt_seq != bt.seq) { bt.seq = w->bt_seq; bt.heard = now; bt.open = false; }
	if (doing) wifi_moves(fresh);
	if (doing_bt) bt_moves();
#if INPUT
	if (input_hush && now - hush_at > 600000000) input_hush = 0;
#endif
	if (state != 1) return;
	__dmb();
	{
		uint32_t t = time_us_32(), n = req_n, i, s;
		S.requests++;
		memset(rep, 0, sizeof rep);
		for (s = i = 0; i < n && i < sizeof req; i++) s += req[i];
		rep[0] = req[0];
		if (n < 2 || n > sizeof req || s & 255) { rep[1] = 3; rep_n = 2; }
		else rep_n = serve(n - 1);
		memset(req, 0, sizeof req);
		if (rep[1] == 3) S.bad++;
		for (s = i = 0; i < rep_n; i++) s += rep[i];
		rep[rep_n++] = -s;
		t = time_us_32() - t;
		if (t > S.late_max) S.late_max = t;
	}
	__dmb();
	state = 2;
}
