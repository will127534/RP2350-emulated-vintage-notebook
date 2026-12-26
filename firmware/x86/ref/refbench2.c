/* refbench2: the reference 386 PC (tiny386, BSD-3, by He Chunhui) on a Linux computer, driven over a socket: one command a
 * line, one line back. Built from tiny386's own files by build.sh; this file is the only one of ours in that program.
 *   refbench2 <ini file> [port, default 7090]        (run.sh starts it on 7091)
 * Started with REF_MIPS=3 in the environment it runs the guest at 3 million instructions a second, no faster.
 * Commands:
 *   shot <file.ppm>   the screen as the VGA has it now (width x height of the ini file)
 *   wait <ms>         let it run that long (real time)
 *   key <sc>          press and release a key, scan code set 1 in hex; e0xx for the extended ones
 *   down <sc> / up <sc>
 *   type <text>       US keyboard; \n = Enter
 *   ftype <text>      type, 8 ms an edge instead of 25
 *   mouse <dx> <dy> <buttons>
 *   stat              instructions run so far and since the last stat, with the rate
 *   text              the text screen, read from video memory (lines joined by \x01)
 *   settle <q> <max>  run until the video memory has not changed for q ms (at most max ms); answers with the instruction
 *                     count at the last change, so "until the prompt" and "until Program Manager" can be measured
 *   seen <text>       run until the text screen shows it (looks every ms); answers with the instruction count
 *   vga               BIOS video mode byte and the main VGA registers
 *   modes             the list of video mode changes so far, with the instruction count of each
 *   regs              the CPU registers
 *   runzero <n>       at most n single steps until real-mode code runs into zeros, then the last 400 places (for hangs)
 *   floppy <file>     put another image in drive A (a file to come: "-" empties the drive)
 *   peek <hex> <n>    n bytes of physical memory, hex
 *   quit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include "pc.h"

uint32_t get_uticks()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint32_t)ts.tv_sec * 1000000 + (uint32_t)ts.tv_nsec / 1000);
}
static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
void *bigmalloc(size_t size) { return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); }
int load_rom(void *phys_mem, const char *file, uword addr, int backward)
{
	FILE *fp = fopen(file, "rb");
	if (!fp) { fprintf(stderr, "load_rom: %s: %s\n", file, strerror(errno)); abort(); }
	fseek(fp, 0, SEEK_END);
	int len = ftell(fp);
	rewind(fp);
	if (fread((char *)phys_mem + (backward ? addr - len : addr), 1, len, fp) != (size_t)len) abort();
	fclose(fp);
	return len;
}
static void redraw(void *opaque, int x, int y, int w, int h) { (void)opaque; (void)x; (void)y; (void)w; (void)h; }

static PC *pc;
static PCConfig conf;
static uint8_t *fb;

static char modes[8192];
static unsigned modes_n, last_sig = ~0u;
static int vreg(int port, int i)
{
	int old = vga_ioport_read(pc->vga, port);
	vga_ioport_write(pc->vga, port, i);
	int v = vga_ioport_read(pc->vga, port + 1);
	vga_ioport_write(pc->vga, port, old);
	return v;
}
static void mode_watch(void)
{
	static int n;
	if (++n & 15) return;
	unsigned bios = (uint8_t)pc->phys_mem[0x449];
	unsigned gr6 = vreg(0x3ce, 6), hde = vreg(0x3d4, 1), vde = vreg(0x3d4, 0x12) | (vreg(0x3d4, 7) & 0x42) << 8;
	unsigned sig = bios | gr6 << 8 | (hde << 16) ^ (vde << 12);
	if (sig == last_sig) return;
	last_sig = sig;
	if (modes_n < sizeof modes - 100)
		modes_n += snprintf(modes + modes_n, 100, "at %ld bios mode %02x, gr6 %02x, cr1 %02x, cr12+ovf %04x\x01", cpui386_get_cycle(pc->cpu), bios, gr6, hde, vde);
}
static uint64_t vhash(void)
{
	uint64_t h = 1469598103934665603ull, *p = (uint64_t *)pc->vga_mem;
	for (int i = 0; i < pc->vga_mem_size / 8; i++) h = (h ^ p[i]) * 1099511628211ull;
	return h ^ (unsigned)(vreg(0x3d4, 14) << 8 | vreg(0x3d4, 15)) ^ (uint64_t)(vreg(0x3d4, 12) << 8 | vreg(0x3d4, 13)) << 20;
}
static int key_ms = 25;
static double mips;	/* environment REF_MIPS: hold the guest to so many million instructions a second (0: as fast as it goes) */
static void run_ms(unsigned ms)
{
	uint64_t end = now_us() + (uint64_t)ms * 1000;
	static uint64_t t0; static long c0;
	do {
		pc_step(pc);
		pc_vga_step(pc);
		mode_watch();
		if (mips > 0) {	/* wait while the guest is ahead of its pace; after a real stall start counting anew */
			uint64_t t = now_us(); long c = cpui386_get_cycle(pc->cpu);
			if (!t0 || t - t0 > 200000) { t0 = t; c0 = c; }
			while ((c - c0) / mips > (double)(now_us() - t0)) usleep(200);
		}
	} while (now_us() < end);
}
static void key(int sc, int down)
{
	ps2_put_keycode(pc->kbd, down, sc);
	run_ms(key_ms);
}
/* US layout: scan code set 1 for each ASCII character, 0x100 = with Shift */
static int sc_of(int c)
{
	static const char *plain = "\x1b" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
	static const char *shift = "\x1b" "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
	if (c == ' ') return 0x39;
	for (int i = 0; i < 53; i++) {
		if (plain[i] && plain[i] == c) return i + 1;
		if (shift[i] && shift[i] == c) return (i + 1) | 0x100;
	}
	return 0;
}
static void type(const char *t)
{
	for (; *t; t++) {
		int c = *t;
		if (c == '\\' && t[1] == 'n') { c = '\n'; t++; }
		int sc = sc_of(c);
		if (!sc) continue;
		if (sc & 0x100) key(0x2a, 1);
		key(sc & 0xff, 1);
		key(sc & 0xff, 0);
		if (sc & 0x100) key(0x2a, 0);
	}
}
static void shot(const char *name)
{
	pc->full_update = 2;
	run_ms(60);
	FILE *f = fopen(name, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", conf.width, conf.height);
	for (int i = 0; i < conf.width * conf.height; i++) {
		uint8_t *p = fb + i * 4, rgb[3] = { p[2], p[1], p[0] };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "refbench2 <ini> [port]\n"); return 1; }
	memset(&conf, 0, sizeof conf);
	conf.mem_size = 8 << 20; conf.vga_mem_size = 256 << 10; conf.width = 720; conf.height = 480; conf.cpu_gen = 3;
	ne2000_set_config_file(argv[1]);
	if (ini_parse(argv[1], parse_conf_ini, &conf)) { fprintf(stderr, "bad ini\n"); return 1; }
	fb = bigmalloc(conf.width * conf.height * 4);
	pc = pc_new(redraw, NULL, fb, &conf);
	load_bios_and_reset(pc);
	pc->boot_start_time = get_uticks();

	int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1, cs = -1;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(argc > 2 ? atoi(argv[2]) : 7090), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { perror("bind"); return 1; }
	fcntl(ls, F_SETFL, O_NONBLOCK);

	char line[512];
	int n = 0;
	long cyc0 = 0;
	uint64_t t0 = now_us();
	mips = getenv("REF_MIPS") ? atof(getenv("REF_MIPS")) : 0;
	while (pc->shutdown_state != 8) {
		run_ms(5);
		if (cs < 0) { cs = accept(ls, NULL, NULL); if (cs >= 0) { fcntl(cs, F_SETFL, O_NONBLOCK); n = 0; } else continue; }
		char ch;
		int r;
		while ((r = read(cs, &ch, 1)) == 1) {
			if (ch != '\n') { if (n < (int)sizeof line - 1) line[n++] = ch; continue; }
			line[n] = 0; n = 0;
			static char out[20000]; strcpy(out, "ok\n"); char *arg = strchr(line, ' ');
			if (arg) *arg++ = 0; else arg = "";
			if (!strcmp(line, "wait")) run_ms(atoi(arg));
			else if (!strcmp(line, "shot")) shot(arg);
			else if (!strcmp(line, "runzero")) {	/* one instruction at a time (real mode) until the CPU runs into zeros; the last places it was at */
				static uint32_t ring[4096][4]; unsigned rn = 0; uint64_t s0 = now_us(); CPUI386_State r; long nn = 0, mx = atol(arg); int zr = 0;
				do {
					if (nn % 64 == 0) { i8254_update_irq(pc->pit); cmos_update_irq(pc->cmos); kbd_step(pc->i8042); }
					cpui386_step(pc->cpu, 1); cpui386_get_state(pc->cpu, &r);
					uint32_t *g = ring[rn++ & 4095]; g[0] = r.seg[1]; g[1] = r.ip; g[2] = r.gpr[0]; g[3] = r.seg[2] << 16 | (r.gpr[4] & 0xffff);
					if (r.seg[1] == 0xf000 && r.ip == 0xe3fe) {
						uint8_t *p = (uint8_t *)pc->phys_mem + ((r.seg[3] * 16 + (r.gpr[6] & 0xffff)) & 0xfffff);
						fprintf(stderr, "int13 at %ld ax %04x bx %04x cx %04x dx %04x es %04x ds:si %04x:%04x", nn, r.gpr[0] & 0xffff, r.gpr[3] & 0xffff, r.gpr[1] & 0xffff, r.gpr[2] & 0xffff, r.seg[0], r.seg[3], r.gpr[6] & 0xffff);
						if ((r.gpr[0] & 0xff00) == 0x4200) for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", p[i]);
						fprintf(stderr, "\n");
					}
					uint32_t lin = (r.seg[1] * 16 + r.ip) & 0xfffff;
					if (!(r.cr0 & 1) && *(uint64_t *)(pc->phys_mem + lin) == 0) { if (++zr > 6) break; } else zr = 0;
				} while (++nn < mx);
				int o = sprintf(out, "ok %ld steps", nn);
				for (unsigned i = rn > 400 ? rn - 400 : 0; i < rn; i++) { uint32_t *g = ring[i & 4095]; o += sprintf(out + o, "\x01%04x:%04x ax %08x ss:sp %08x", g[0], g[1], g[2], g[3]); }
				strcpy(out + o, "\n");
			}
			else if (!strcmp(line, "type")) type(arg);
			else if (!strcmp(line, "regs")) {
				CPUI386_State r; memset(&r, 0, sizeof r); cpui386_get_state(pc->cpu, &r);
				sprintf(out, "ok ax %08x cx %08x dx %08x bx %08x sp %08x bp %08x si %08x di %08x es %04x cs %04x ss %04x ds %04x ip %08x fl %08x cr0 %08x cr3 %08x\n", r.gpr[0], r.gpr[1], r.gpr[2], r.gpr[3],
					r.gpr[4], r.gpr[5], r.gpr[6], r.gpr[7], r.seg[0], r.seg[1], r.seg[2], r.seg[3], r.ip, r.flags, r.cr0, r.cr3);
			}
			else if (!strcmp(line, "seen")) {
				uint64_t s0 = now_us(); int f = 0, n = strlen(arg);
				while (!f && n && now_us() - s0 < 60000000) {
					run_ms(1);
					for (int i = 0; !f && i + n <= 80 * 25; i++) { int k = 0; while (k < n && pc->vga_mem[(i + k) * 4] == arg[k]) k++; f = k == n; }
				}
				sprintf(out, "ok %s at %ld, %.1f s\n", f ? "seen" : "NOT SEEN", cpui386_get_cycle(pc->cpu), (now_us() - t0) / 1e6);
			}
			else if (!strcmp(line, "ftype")) { key_ms = 8; type(arg); key_ms = 25; }
			else if (!strcmp(line, "floppy")) sprintf(out, "ok %d\n", emulink_attach_floppy(pc->emulink, 0, *arg == '-' ? NULL : arg));
			else if (!strcmp(line, "modes")) sprintf(out, "ok %s\n", modes);
			else if (!strcmp(line, "vga")) sprintf(out, "ok bios mode %02x, gr5 %02x gr6 %02x, cr1 %02x cr7 %02x cr9 %02x cr12 %02x cr13 %02x, sr1 %02x sr4 %02x\n", (uint8_t)pc->phys_mem[0x449],
				vreg(0x3ce, 5), vreg(0x3ce, 6), vreg(0x3d4, 1), vreg(0x3d4, 7), vreg(0x3d4, 9), vreg(0x3d4, 0x12), vreg(0x3d4, 0x13), vreg(0x3c4, 1), vreg(0x3c4, 4));
			else if (!strcmp(line, "peek")) { unsigned a = 0, k = 16; sscanf(arg, "%x %u", &a, &k); int o = sprintf(out, "ok"); while (k-- && a < (unsigned long)pc->phys_mem_size && o < 19000) o += sprintf(out + o, " %02x", (uint8_t)pc->phys_mem[a++]); strcpy(out + o, "\n"); }
			else if (!strcmp(line, "text")) {
				int o = sprintf(out, "ok "), w = vreg(0x3d4, 1) + 1, st = vreg(0x3d4, 12) << 8 | vreg(0x3d4, 13);
				if (vreg(0x3ce, 6) & 1) o += sprintf(out + o, "(graphics)");
				else for (int y = 0; y < 25; y++) {
					int e = o;
					for (int x = 0; x < w; x++) { uint8_t ch = pc->vga_mem[((st + y * w + x) * 4) & (pc->vga_mem_size - 1)]; out[o++] = ch < 32 || ch > 126 ? (ch ? '#' : ' ') : ch; if (out[o - 1] != ' ') e = o; }
					o = e; out[o++] = 1;
				}
				strcpy(out + o, "\n");
			} else if (!strcmp(line, "settle")) {
				int q = 1000, mx = 60000; sscanf(arg, "%d %d", &q, &mx);
				uint64_t s0 = now_us(), tl = s0, h = vhash(); long cl = cpui386_get_cycle(pc->cpu), c0 = cl;
				while (now_us() - tl < (uint64_t)q * 1000 && now_us() - s0 < (uint64_t)mx * 1000) {
					run_ms(10);
					uint64_t k = vhash();
					if (k != h) { h = k; tl = now_us(); cl = cpui386_get_cycle(pc->cpu); }
				}
				sprintf(out, "ok %s: last change at %ld, %ld instructions and %.2f s after the command (%.2f million a second)\n", now_us() - tl >= (uint64_t)q * 1000 ? "settled" : "STILL CHANGING",
					cl, cl - c0, (tl - s0) / 1e6, tl > s0 ? (cl - c0) / (double)(tl - s0) : 0);
			}
			else if (!strcmp(line, "key")) { int sc = strtol(arg, NULL, 16); key(sc, 1); key(sc, 0); }
			else if (!strcmp(line, "down")) key(strtol(arg, NULL, 16), 1);
			else if (!strcmp(line, "up")) key(strtol(arg, NULL, 16), 0);
			else if (!strcmp(line, "mouse")) { int dx = 0, dy = 0, b = 0; sscanf(arg, "%d %d %d", &dx, &dy, &b); ps2_mouse_event(pc->mouse, dx, dy, 0, b); run_ms(20); }
			else if (!strcmp(line, "stat")) {
				long c = cpui386_get_cycle(pc->cpu);
				uint64_t t = now_us();
				snprintf(out, 256, "ok instructions %ld, since last %ld in %.2f s = %.2f million a second\n", c, c - cyc0,
					 (t - t0) / 1e6, (c - cyc0) / ((t - t0) / 1e6) / 1e6);
				cyc0 = c; t0 = t;
			} else if (!strcmp(line, "quit")) return 0;
			else strcpy(out, "what?\n");
			if (write(cs, out, strlen(out)) < 0) break;
		}
		if (r == 0) { close(cs); cs = -1; }
	}
	return 0;
}
