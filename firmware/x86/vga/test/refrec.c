/* refrec: the reference PC behind a socket (as ../../ref/refbench2.c) that also records what the guest does to the VGA.
 * More commands:
 *   rec <file> / recstop		start and stop a log (test/refglue.h)
 *   frame <name>			mark a picture to compare in it
 *   int10 <ax> <bx> <cx> <dx> [bp]	with the boot sector of mkboot.py: one BIOS call, registers in hex
 *   outb <port> <val>		a port write as if from the guest
 *   fps <ms> <n>			n frame marks, ms apart
 *   quiet <name>		run until the screen has not been written to for 300 ms (at most 20 s), then "frame"; answers the instructions
 *				from the last key going down to the last write
 * REF_MIPS=3 in the environment holds the guest to 3 million instructions a second.
 * An argument after the port: the log file to start before the machine does. */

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
#include "refglue.h"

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

static double mips;
static long key_cyc; static uint32_t key_us;
static long cyc(void) { return cpui386_get_cycle(pc->cpu); }
static void run_ms(unsigned ms)
{
	uint64_t end = now_us() + (uint64_t)ms * 1000;
	do {
		pc_step(pc);
		pc_vga_step(pc);
		if (mips > 0) {		/* as in x86/ref/refbench2.c */
			static uint64_t t0; static long c0;
			uint64_t t = now_us(); long c = cyc();
			if (!t0 || t - t0 > 200000) { t0 = t; c0 = c; }
			while ((c - c0) / mips > (double)(now_us() - t0)) usleep(200);
		}
	} while (now_us() < end);
}
static void key(int sc, int down)
{
	if (down) { key_cyc = cyc(); key_us = get_uticks(); }
	ps2_put_keycode(pc->kbd, down, sc);
	run_ms(25);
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
	if (argc < 2) { fprintf(stderr, "refbench <ini> [port]\n"); return 1; }
	memset(&conf, 0, sizeof conf);
	conf.mem_size = 8 << 20; conf.vga_mem_size = 256 << 10; conf.width = 720; conf.height = 480; conf.cpu_gen = 3;
	ne2000_set_config_file(argv[1]);
	if (ini_parse(argv[1], parse_conf_ini, &conf)) { fprintf(stderr, "bad ini\n"); return 1; }
	fb = bigmalloc(conf.width * conf.height * 4);
	pc = pc_new(redraw, NULL, fb, &conf);
	if (argc > 3) log_start(pc->vga, argv[3]);
	load_bios_and_reset(pc);
	pc->boot_start_time = get_uticks();

	mips = getenv("REF_MIPS") ? atof(getenv("REF_MIPS")) : 0;
	cyc_hook = cyc;
	int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1, cs = -1;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(argc > 2 ? atoi(argv[2]) : 7090), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { perror("bind"); return 1; }
	fcntl(ls, F_SETFL, O_NONBLOCK);

	char line[512];
	int n = 0;
	long cyc0 = 0;
	uint64_t t0 = now_us();
	while (pc->shutdown_state != 8) {
		run_ms(5);
		if (cs < 0) { cs = accept(ls, NULL, NULL); if (cs >= 0) { fcntl(cs, F_SETFL, O_NONBLOCK); n = 0; } else continue; }
		char ch;
		int r;
		while ((r = read(cs, &ch, 1)) == 1) {
			if (ch != '\n') { if (n < (int)sizeof line - 1) line[n++] = ch; continue; }
			line[n] = 0; n = 0;
			char out[256] = "ok\n", *arg = strchr(line, ' ');
			if (arg) *arg++ = 0; else arg = "";
			if (!strcmp(line, "wait")) run_ms(atoi(arg));
			else if (!strcmp(line, "shot")) shot(arg);
			else if (!strcmp(line, "type")) type(arg);
			else if (!strcmp(line, "key")) { int sc = strtol(arg, NULL, 16); key(sc, 1); key(sc, 0); }
			else if (!strcmp(line, "down")) key(strtol(arg, NULL, 16), 1);
			else if (!strcmp(line, "up")) key(strtol(arg, NULL, 16), 0);
			else if (!strcmp(line, "mouse")) { int dx = 0, dy = 0, b = 0; sscanf(arg, "%d %d %d", &dx, &dy, &b); ps2_mouse_event(pc->mouse, dx, dy, 0, b); run_ms(20); }
			else if (!strcmp(line, "stat")) {
				long c = cpui386_get_cycle(pc->cpu);
				uint64_t t = now_us();
				snprintf(out, sizeof out, "ok instructions %ld, since last %ld in %.2f s = %.2f million a second\n", c, c - cyc0,
					 (t - t0) / 1e6, (c - cyc0) / ((t - t0) / 1e6) / 1e6);
				cyc0 = c; t0 = t;
			}
			else if (!strcmp(line, "rec")) log_start(pc->vga, arg);
			else if (!strcmp(line, "recstop")) log_start(pc->vga, NULL);
			else if (!strcmp(line, "frame")) log_frame(pc->vga, fb, arg);
			else if (!strcmp(line, "quiet")) {
				uint32_t t = get_uticks();
				last_us = t;
				while (get_uticks() - last_us < 300000 && get_uticks() - t < 20000000) run_ms(5);
				long c = last_cyc - key_cyc; uint32_t us = last_us - key_us;
				log_frame(pc->vga, fb, arg);
				sprintf(out, "ok %.3f million instructions, %.0f ms\n", c > 0 ? c / 1e6 : 0, c > 0 ? us / 1e3 : 0);
			}
			else if (!strcmp(line, "fps")) { int ms = 100, k = 1; char nm[16]; sscanf(arg, "%d %d", &ms, &k); for (int i = 0; i < k; i++) { run_ms(ms); sprintf(nm, "f%d", i); log_frame(pc->vga, fb, nm); } }
			else if (!strcmp(line, "outb")) { unsigned p = 0, x = 0; sscanf(arg, "%x %x", &p, &x); vga_ioport_write(pc->vga, p, x); }
			else if (!strcmp(line, "int10")) {
				unsigned r[5] = { 0 };
				uint8_t *m = (uint8_t *)pc->phys_mem + 0x600;
				sscanf(arg, "%x %x %x %x %x", r, r + 1, r + 2, r + 3, r + 4);
				for (int i = 0; i < 4; i++) { m[2 + 2 * i] = r[i]; m[3 + 2 * i] = r[i] >> 8; }
				m[12] = r[4]; m[13] = r[4] >> 8;
				m[0] = 1;
				for (int i = 0; i < 500 && m[0]; i++) run_ms(2);
				sprintf(out, "%s ax %04x bx %04x cx %04x dx %04x\n", m[0] ? "no answer" : "ok", m[2] | m[3] << 8, m[4] | m[5] << 8, m[6] | m[7] << 8, m[8] | m[9] << 8);
			}
			else if (!strcmp(line, "quit")) { log_start(pc->vga, NULL); return 0; }
			else strcpy(out, "what?\n");
			if (write(cs, out, strlen(out)) < 0) break;
		}
		if (r == 0) { close(cs); cs = -1; }
	}
	return 0;
}
