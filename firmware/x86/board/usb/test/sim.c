/* sim.c: a USB port that is not there, for trying ../usb_*.c, ../../input/input.c and TinyUSB's own hub, HID and mass storage code on the Pi, inside pcbench
 * (hook.h): a host controller for TinyUSB, and behind it the board's hub with the built-in keyboard on port 4, and keyboards, mice and sticks to be plugged into
 * ports 1 - 3 and pulled out at any moment. What is NOT tried here: the RP2350's controller and its driver (hcd_rp2040.c), and real devices' moods.
 * Commands on the port after pcbench's (xc.py <port + 1> ...), one line each:
 *   plug <1-3> kbd|mouse|both|stick <image>|dead	dead: attaches, then answers nothing
 *   pull <port> | pullat <port> <n>			after n more packets
 *   hub 0|1				the hub leaves the bus / comes back
 *   key <port> <modifiers> <hid> | mouse <port> <dx> <dy> <buttons> | speed <bytes a ms, 0 = at once> | attention <0|1> (the stick refuses its next command)
 *   hang <0|1>	the stick stops answering | stat | cut <n> (host power off for 60 ms, n times, at moving moments) */
#define SIM_C
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "pico/stdlib.h"
#include "tusb.h"
#include "host/hcd.h"
#include "input.h"
#include "usb.h"
#include "hook.h"

/* ---- the chip */
static uint64_t t_zero;
static uint64_t host_us(void) { struct timespec s; clock_gettime(CLOCK_MONOTONIC, &s); return (uint64_t)s.tv_sec * 1000000 + s.tv_nsec / 1000; }
uint64_t time_us_64(void) { return host_us() - t_zero; }
void sleep_us(uint64_t us) { usleep(us); }
static bool power;
static void bus_power(bool on);
void gpio_put(unsigned pin, bool v) { if (pin == 3 && v != power) { power = v; bus_power(v); } }
void trackpad_poll(void) {}
bool trackpad_bus_busy(void) { return false; }
void kbd_i2c_poll(void) {}
volatile uint32_t kbd_i2c_send, usb_faults[USB_F_N];

/* the second stack is a thread here, and only one of the two runs */
static sem_t go_main, go_usb; static pthread_t usb_thread; static bool usb_there;
void usb_main(void);
static void *usb_entry(void *x) { (void)x; usb_main(); return NULL; }
void swap(uint32_t **save, uint32_t *to)
{
	(void)save; (void)to;
	if (!usb_there) { usb_there = true; pthread_create(&usb_thread, NULL, usb_entry, NULL); sem_wait(&go_main); return; }
	if (pthread_equal(pthread_self(), usb_thread)) { sem_post(&go_main); sem_wait(&go_usb); }
	else { sem_post(&go_usb); sem_wait(&go_main); }
}

/* ---- devices */
enum { NONE, HUBDEV, KBDDEV, MOUSEDEV, BOTHDEV, STICKDEV, DEADDEV };
struct dev {
	int kind, addr, next_addr, port; bool on;	/* on: its port has been reset */
	uint8_t resp[256]; int resp_len;
	uint8_t q[64][8]; int qlen, qw, qr; int q2w, q2r; uint8_t q2[64][8];
	int fd; uint32_t blocks; int stage; uint8_t cbw[31]; uint32_t left, tag; uint64_t pos; uint8_t status, sense; bool attention;
} dv[5];				/* 0 the hub, 1 - 4 the ports */
static struct { bool conn, c_conn, c_reset, enabled, powered; } pt[5];
static bool root_on, root_told, inited, hang; static int speed; static int pull_port, pull_n;
static struct { bool used; uint8_t a, ep; uint8_t *buf; uint32_t len, got; uint64_t at; } xf[16];
static bool ctrl_busy; static struct { uint8_t a, ep; uint8_t s[8]; uint8_t *buf; uint16_t len; bool setup; uint64_t since; } cx;
static int events, cuts; static uint32_t packets;

static struct dev *at(uint8_t a) { for (int i = 0; i < 5; i++) if (dv[i].kind && dv[i].on && dv[i].addr == a && (i ? pt[i].conn && root_on && dv[0].addr : root_on)) return &dv[i]; return NULL; }
static void bus_power(bool on)
{
	if (root_on == on) return;
	root_on = on;
	for (int i = 0; i < 5; i++) { dv[i].addr = 0; dv[i].on = i == 0; dv[i].stage = 0; pt[i].enabled = pt[i].c_reset = false; pt[i].c_conn = dv[i].kind != NONE; pt[i].conn = dv[i].kind != NONE; }
}
static void port_change(int p, bool in) { pt[p].conn = in; pt[p].c_conn = true; pt[p].enabled = false; dv[p].on = false; dv[p].addr = 0; }
static void pull(int p) { port_change(p, false); if (dv[p].kind == STICKDEV) close(dv[p].fd); dv[p].kind = NONE; }

static const uint8_t d_iface[][64] = {
	[HUBDEV] = { 9,2,25,0,1,1,0,0xe0,50, 9,4,0,0,1,9,0,0,0, 7,5,0x81,3,1,0,12 },
	[KBDDEV] = { 9,2,34,0,1,1,0,0xa0,50, 9,4,0,0,1,3,1,1,0, 9,0x21,0x11,1,0,1,0x22,63,0, 7,5,0x81,3,8,0,10 },
	[MOUSEDEV] = { 9,2,34,0,1,1,0,0xa0,50, 9,4,0,0,1,3,1,2,0, 9,0x21,0x11,1,0,1,0x22,52,0, 7,5,0x81,3,4,0,10 },
	[BOTHDEV] = { 9,2,59,0,2,1,0,0xa0,50, 9,4,0,0,1,3,1,1,0, 9,0x21,0x11,1,0,1,0x22,63,0, 7,5,0x81,3,8,0,10, 9,4,1,0,1,3,1,2,0, 9,0x21,0x11,1,0,1,0x22,52,0, 7,5,0x82,3,4,0,10 },
	[STICKDEV] = { 9,2,32,0,1,1,0,0x80,50, 9,4,0,0,2,8,6,0x50,0, 7,5,0x81,2,64,0,0, 7,5,0x02,2,64,0,0 },
};
/* a control request: the answer goes to resp; false = stall */
static bool request(struct dev *d, const uint8_t *s)
{
	int type = s[0], rq = s[1], val = s[2] | s[3] << 8, idx = s[4] | s[5] << 8;
	d->resp_len = 0;
	if (type == 0x80 && rq == 6 && val >> 8 == 1) {
		uint8_t r[18] = { 18, 1, 0, 2, d->kind == HUBDEV ? 9 : 0, 0, 0, 64, 0x34, 0x12, d->kind, 0, 0, 1, 0, 0, 0, 1 };
		memcpy(d->resp, r, d->resp_len = 18);
	} else if (type == 0x80 && rq == 6 && val >> 8 == 2) { const uint8_t *c = d_iface[d->kind]; memcpy(d->resp, c, d->resp_len = c[2]); }
	else if (type == 0 && rq == 5) d->next_addr = val | 0x100;
	else if (type == 0 && rq == 9) d->stage = 0;
	else if (type == 0x81 && rq == 6) { memset(d->resp, 0, 64); d->resp_len = 63; }
	else if (type == 0x21) ;							/* SET_IDLE, SET_PROTOCOL, SET_REPORT (lamps) */
	else if (type == 0xa1 && rq == 0xfe) { d->resp[0] = 0; d->resp_len = 1; }
	else if (type == 0xa0 && rq == 6) { uint8_t r[9] = { 9, 0x29, 4, 0, 0, 50, 50, 0, 0xff }; memcpy(d->resp, r, d->resp_len = 9); }
	else if (type == 0xa3) {
		uint8_t r[4] = { pt[idx].conn | pt[idx].enabled << 1, 1, pt[idx].c_conn | pt[idx].c_reset << 4, 0 };
		memcpy(d->resp, r, d->resp_len = 4);
	} else if (type == 0xa0) { memset(d->resp, 0, 4); d->resp_len = 4; }
	else if (type == 0x23 && rq == 3) { if (val == 4 && pt[idx].conn) { pt[idx].enabled = pt[idx].c_reset = true; dv[idx].on = true; dv[idx].addr = 0; dv[idx].stage = 0; } }
	else if (type == 0x23 && rq == 1) { if (val == 1) { pt[idx].enabled = false; dv[idx].on = false; } else if (val == 16) pt[idx].c_conn = false; else if (val == 20) pt[idx].c_reset = false; }
	else return false;
	return true;
}
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void scsi(struct dev *d)
{
	const uint8_t *c = d->cbw + 15;
	d->left = d->cbw[8] | d->cbw[9] << 8 | d->cbw[10] << 16 | (uint32_t)d->cbw[11] << 24;
	d->status = 0; memset(d->resp, 0, 64);
	if (d->attention && c[0] != 3) { d->attention = false; d->status = 1; d->sense = 6; }
	else switch (c[0]) {
	case 0x00: break;
	case 0x03: d->resp[0] = 0x70; d->resp[2] = d->sense; d->resp[7] = 10; d->sense = 0; break;
	case 0x12: d->resp[1] = 0x80; d->resp[4] = 31; memcpy(d->resp + 8, "SIM     STICK", 13); break;
	case 0x25: { uint32_t l = d->blocks - 1; d->resp[0] = l >> 24; d->resp[1] = l >> 16; d->resp[2] = l >> 8; d->resp[3] = l; d->resp[6] = 2; break; }
	case 0x28: case 0x2a: d->pos = (uint64_t)be32(c + 2) * 512; if (be32(c + 2) + d->left / 512 > d->blocks) d->status = 1; break;
	default: d->status = 1; d->sense = 5;
	}
	d->stage = d->left ? 1 : 2;
}
/* up to n bytes of a bulk transfer; returns how many, or -1 = the device is not ready */
static int bulk(struct dev *d, bool in, uint8_t *b, uint32_t n, bool *end)
{
	*end = false;
	if (hang) return -1;
	if (d->stage == 0) { if (in || n < 31) return -1; memcpy(d->cbw, b, 31); scsi(d); *end = true; return 31; }
	if (d->stage == 1) {
		bool rw = d->cbw[15] == 0x28 || d->cbw[15] == 0x2a;
		if (n > d->left) n = d->left;
		if (rw) { ssize_t k = in ? pread(d->fd, b, n, d->pos) : pwrite(d->fd, b, n, d->pos); if (k != (ssize_t)n) d->status = 1; d->pos += n; }
		else memcpy(b, d->resp, n > 64 ? 64 : n);
		d->left -= n;
		if (!d->left) { d->stage = 2; *end = true; }
		return n;
	}
	if (!in) return -1;
	uint8_t w[13] = { 'U', 'S', 'B', 'S', d->cbw[4], d->cbw[5], d->cbw[6], d->cbw[7], 0, 0, 0, 0, d->status };
	memcpy(b, w, 13); d->stage = 0; *end = true;
	return 13;
}
static void tick(void)				/* one round of the bus */
{
	static uint64_t last; uint64_t t = host_us();
	if (t - last < 1000 && speed) return;
	last = t;
	if (inited && root_told != root_on) { root_told = root_on; hcd_event_t e = { .event_id = root_on ? HCD_EVENT_DEVICE_ATTACH : HCD_EVENT_DEVICE_REMOVE }; hcd_event_handler(&e, false); }
	if (ctrl_busy) {
		struct dev *d = at(cx.a);
		if (d && d->kind != DEADDEV) {
			ctrl_busy = false; packets++;
			if (cx.setup) { bool ok = request(d, cx.s); hcd_event_xfer_complete(cx.a, 0, ok ? 8 : 0, ok ? XFER_RESULT_SUCCESS : XFER_RESULT_STALLED, true); }
			else {
				uint32_t n = 0;
				if (cx.ep & 0x80 && cx.len) { n = d->resp_len < cx.len ? d->resp_len : cx.len; memcpy(cx.buf, d->resp, n); }
				else { n = cx.len; if (d->next_addr & 0x100) { d->addr = d->next_addr & 0xff; d->next_addr = 0; } }
				hcd_event_xfer_complete(cx.a, cx.ep, n, XFER_RESULT_SUCCESS, true);
			}
		}
	}
	for (int i = 0; i < 16; i++) if (xf[i].used) {
		struct dev *d = at(xf[i].a);
		if (!d) continue;
		int n = -1; bool end = true;
		if (d->kind == HUBDEV) { uint8_t m = 0; for (int p = 1; p < 5; p++) if (pt[p].c_conn | pt[p].c_reset) m |= 1 << p; if (m) { xf[i].buf[0] = m; n = 1; } }
		else if (d->kind == STICKDEV) {
			uint32_t want = xf[i].len - xf[i].got;
			if (speed && want > (uint32_t)speed) want = speed;
			n = bulk(d, xf[i].ep & 0x80, xf[i].buf + xf[i].got, want, &end);
			if (n > 0) { xf[i].got += n; if (!end && xf[i].got < xf[i].len) { packets++; n = -1; } else n = xf[i].got; }
		} else if (xf[i].ep == 0x81 && d->qr != d->qw) { memcpy(xf[i].buf, d->q[d->qr++ & 63], n = d->kind == MOUSEDEV ? 4 : 8); }
		else if (xf[i].ep == 0x82 && d->q2r != d->q2w) { memcpy(xf[i].buf, d->q2[d->q2r++ & 63], n = 4); }
		if (n < 0) continue;
		xf[i].used = false; packets++;
		hcd_event_xfer_complete(xf[i].a, xf[i].ep, n, XFER_RESULT_SUCCESS, true);
	}
	if (pull_n && packets >= (uint32_t)pull_n) { pull_n = 0; if (pull_port == 0) cuts = 1; else if (dv[pull_port].kind) pull(pull_port); }
}

/* ---- the controller, for TinyUSB */
bool hcd_init(uint8_t r, const tusb_rhport_init_t *i) { (void)r; (void)i; inited = true; root_told = false; return true; }
bool hcd_deinit(uint8_t r) { (void)r; inited = false; ctrl_busy = false; memset(xf, 0, sizeof xf); return true; }
void hcd_int_enable(uint8_t r) { (void)r; }
void hcd_int_disable(uint8_t r) { (void)r; }
void hcd_int_handler(uint8_t r, bool i) { (void)r; (void)i; }
uint32_t hcd_frame_number(uint8_t r) { (void)r; return time_us_64() / 1000; }
bool hcd_port_connect_status(uint8_t r) { (void)r; return root_on; }
void hcd_port_reset(uint8_t r) { (void)r; }
void hcd_port_reset_end(uint8_t r) { (void)r; }
tusb_speed_t hcd_port_speed_get(uint8_t r) { (void)r; if (!root_on) usb_faults[USB_F_SPEED]++; return TUSB_SPEED_FULL; }
void hcd_device_close(uint8_t r, uint8_t a) { (void)r; if (ctrl_busy && cx.a == a) ctrl_busy = false; if (a) for (int i = 0; i < 16; i++) if (xf[i].used && xf[i].a == a) xf[i].used = false; }
bool hcd_edpt_open(uint8_t r, uint8_t a, tusb_desc_endpoint_t const *e) { (void)r; (void)a; (void)e; return true; }
bool hcd_setup_send(uint8_t r, uint8_t a, const uint8_t s[8]) { (void)r; if (ctrl_busy) { printf("two control requests at once\n"); events++; } cx.a = a; cx.ep = 0; memcpy(cx.s, s, 8); cx.setup = true; cx.since = host_us(); ctrl_busy = true; return true; }
bool hcd_edpt_xfer(uint8_t r, uint8_t a, uint8_t ep, uint8_t *b, uint16_t n)
{
	(void)r;
	if (!(ep & 15)) { cx.a = a; cx.ep = ep; cx.buf = b; cx.len = n; cx.setup = false; cx.since = host_us(); ctrl_busy = true; return true; }
	for (int i = 0; i < 16; i++) if (!xf[i].used) { xf[i].a = a; xf[i].ep = ep; xf[i].buf = b; xf[i].len = n; xf[i].got = 0; xf[i].used = true; return true; }
	return false;
}
bool hcd_edpt_abort_xfer(uint8_t r, uint8_t a, uint8_t ep) { (void)r; if (ep & 15) return false; if (ctrl_busy && cx.a == a) { ctrl_busy = false; return true; } return false; }
bool hcd_edpt_clear_stall(uint8_t r, uint8_t a, uint8_t ep) { (void)r; (void)a; (void)ep; return false; }
bool usb_hcd_watch(uint32_t us)
{
	if (!ctrl_busy || host_us() - cx.since < us) return false;
	ctrl_busy = false;
	hcd_event_xfer_complete(cx.a, cx.ep, 0, XFER_RESULT_FAILED, false);
	return true;
}

/* ---- commands */
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static volatile bool alive;
extern volatile struct { uint32_t go; int32_t kind, a, b; } usb_test;
static void command(char *l, char *out)
{
	char w[8][100] = { { 0 } }; int n = sscanf(l, "%99s %99s %99s %99s %99s %99s", w[0], w[1], w[2], w[3], w[4], w[5]), p = atoi(w[1]) & 3;
	strcpy(out, "ok\n");
	if (!strcmp(w[0], "plug") && n >= 3) {
		static const char *k[] = { "", "", "kbd", "mouse", "both", "stick", "dead" };
		if (dv[p].kind) pull(p);
		memset(&dv[p], 0, sizeof dv[p]);
		for (int i = 2; i < 7; i++) if (!strcmp(w[2], k[i])) dv[p].kind = i;
		if (dv[p].kind == STICKDEV) { dv[p].fd = open(w[3], O_RDWR); if (dv[p].fd < 0) { dv[p].kind = NONE; strcpy(out, "no such image\n"); return; } dv[p].blocks = lseek(dv[p].fd, 0, SEEK_END) / 512; dv[p].attention = true; }
		if (dv[p].kind) port_change(p, true);
	} else if (!strcmp(w[0], "pull")) { if (dv[p].kind) pull(p); }
	else if (!strcmp(w[0], "pullat")) { pull_port = p; packets = 0; pull_n = atoi(w[2]); }
	else if (!strcmp(w[0], "hub")) bus_power(atoi(w[1]));
	else if (!strcmp(w[0], "key")) { struct dev *d = &dv[p]; uint8_t r[8] = { atoi(w[2]), 0, strtol(w[3], NULL, 16) }; memcpy(d->q[d->qw++ & 63], r, 8); }
	else if (!strcmp(w[0], "mouse")) { struct dev *d = &dv[p]; uint8_t r[8] = { atoi(w[4]), atoi(w[2]), atoi(w[3]) }; if (d->kind == BOTHDEV) memcpy(d->q2[d->q2w++ & 63], r, 8); else memcpy(d->q[d->qw++ & 63], r, 8); }
	else if (!strcmp(w[0], "speed")) speed = atoi(w[1]);
	else if (!strcmp(w[0], "hang")) hang = atoi(w[1]);
	else if (!strcmp(w[0], "attention")) dv[p].attention = true;
	else if (!strcmp(w[0], "cut")) { usb_test.kind = 8; usb_test.a = atoi(w[1]); usb_test.b = 37; usb_test.go = 1; }
	else if (!strcmp(w[0], "stat")) {
		struct usb_stat *s = &usb_stat; struct usb_disk_stat *k = &usb_disk_stat; struct input_stat *i = &input_stat;
		int m = sprintf(out, "role %u, starts %u again %u, attach %u remove %u mount %u umount %u, reports %u (kbd %u mouse %u own %u other %u), watches %u %u %u, asserts %u, ", s->role, s->starts, s->again, s->attaches,
			s->removes, s->mounts, s->umounts, s->reports, s->kbd, s->mouse, s->own, s->other, s->w_ctrl, s->w_enum, s->w_hub, s->asserts);
		m += sprintf(out + m, "speed faults %u; devices:", usb_faults[0]);
		for (int j = 0; j < 5; j++) if (s->dev[j].id) m += sprintf(out + m, " %d:%08x/%x/%x", j + 1, s->dev[j].id, s->dev[j].where, s->dev[j].what);
		sprintf(out + m, "; stick state %u mode %u blocks %u pc %u, r %u w %u, sectors r %u w %u, retries %u errors %u timeouts %u refused %u, busy %u ms max %u ms, waited %u ms; keys %u/%u, buttons %u/%u, moved %d,%d, packets %u; lamps %u\n",
			k->state, k->mode, k->blocks, k->pc_blocks, k->reads, k->writes, k->sec_r, k->sec_w, k->retries, k->errors, k->timeouts, k->refused, k->busy_ms, k->max_ms, k->waited_ms,
			i->makes, i->breaks, i->downs, i->ups, i->sum_x, i->sum_y, i->pk, s->lamps);
	} else strcpy(out, "what?\n");
}
static int ctl_port = 7101;
static void *core0(void *x)
{
	(void)x;
	int ls = socket(AF_INET, SOCK_STREAM, 0), on = 1, cs = -1, n = 0; static char line[512], out[4096];
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(ctl_port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { perror("bind (sim)"); exit(1); }
	fcntl(ls, F_SETFL, O_NONBLOCK);
	usb_start(true);
	for (;;) {
		tick(); usb_poll();
		if (cs < 0) { cs = accept(ls, NULL, NULL); n = 0; if (cs >= 0) fcntl(cs, F_SETFL, O_NONBLOCK); }
		else {
			char ch; int r;
			while ((r = read(cs, &ch, 1)) > 0) { if (ch != '\n') { if (n < 500) line[n++] = ch; continue; } line[n] = 0; n = 0; command(line, out); if (write(cs, out, strlen(out)) < 0) break; }
			if (!r) { close(cs); cs = -1; }
		}
		usleep(20);
	}
}

/* ---- the machine */
static int (*file_io)(int, uint32_t, uint32_t, uint8_t *, int);
static int sim_io(int u, uint32_t lba, uint32_t n, uint8_t *b, int w) { return u == PC_HD1 ? usb_disk_io(lba, n, b, w) : file_io(u, lba, n, b, w); }
static uint32_t sim_size(int u, uint32_t n) { return u == PC_HD1 ? usb_disk_boot() : n; }
void sim_pc_init(pc_config *cfg)
{
	static pthread_t t;
	t_zero = host_us();
	sem_init(&go_main, 0, 0); sem_init(&go_usb, 0, 0);
	dv[0].kind = HUBDEV; dv[0].fd = -1; dv[4].kind = KBDDEV;
	if (getenv("SIM_PORT")) ctl_port = atoi(getenv("SIM_PORT"));
	if (getenv("STICK")) { char l[300], o[100]; snprintf(l, sizeof l, "plug 2 stick %s", getenv("STICK")); command(l, o); printf("stick at the start: %s", o); }
	pthread_create(&t, NULL, core0, NULL);
	file_io = cfg->disk_io; cfg->disk_io = sim_io; cfg->disk_size = sim_size;
	pc_init(cfg);
}
uint32_t sim_pc_run(int n) { input_feed(); return pc_run(n); }
