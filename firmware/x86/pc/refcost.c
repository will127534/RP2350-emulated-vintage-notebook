/* refcost: the reference PC (tiny386 with its own devices) for cost figures. Built by REFCOST=1 ./build.sh. The clock is made from the
 * instruction count (3rd argument, instructions a microsecond), HLT skips 100 us, and the commands mark, until, text.
 * The reference 386 PC (tiny386, BSD-3, by He Chunhui) on a Linux computer, driven over a socket: one command a line, one line back.
 *   refbench <ini file> [port, default 7090]
 * Commands:
 *   shot <file.ppm>   the screen as the VGA has it now (width x height of the ini file)
 *   wait <ms>         let it run that long (real time)
 *   key <sc>          press and release a key, scan code set 1 in hex; e0xx for the extended ones
 *   down <sc> / up <sc>
 *   type <text>       US keyboard; \n = Enter
 *   mouse <dx> <dy> <buttons>
 *   stat              instructions run so far and since the last stat, with the rate
 *   quit
 * Built from tiny386's own files; this file is the only one of ours in that program. */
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

static CPUI386 *thecpu;
static double mips = 20;
static uint64_t skipped;
static uint64_t now_us(void) { return thecpu ? (uint64_t)(cpui386_get_cycle(thecpu) / mips) + skipped : 0; }
uint32_t get_uticks() { return now_us(); }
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

static void run_ms(unsigned ms)
{
	uint64_t end = now_us() + (uint64_t)ms * 1000;
	do {
		long c = cpui386_get_cycle(pc->cpu);
		pc_step(pc);
		if (cpui386_get_cycle(pc->cpu) == c) skipped += 100;
		pc_vga_step(pc);
	} while (now_us() < end);
}
static void key(int sc, int down)
{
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
	thecpu = pc->cpu;
	if (argc > 3) mips = atof(argv[3]);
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
	while (pc->shutdown_state != 8) {
		if (cs < 0) usleep(2000);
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
			else if (!strcmp(line, "peek")) {
				unsigned ad = 0, k = 16;
				static char o2[16384];
				int m = 0;
				sscanf(arg, "%x %u", &ad, &k);
				for (unsigned i = 0; i < k && i < 4096; i++) m += sprintf(o2 + m, "%02x ", (unsigned char)pc->phys_mem[ad + i]);
				strcpy(o2 + m, "\n");
				if (write(cs, o2, strlen(o2)) < 0) break;
				continue;
			}
			else if (!strcmp(line, "mark")) {	/* mark <hex addr> <value>: run until that byte of memory has the value */
				unsigned ad = 0, v = 0;
				sscanf(arg, "%x %u", &ad, &v);
				uint64_t e = now_us() + 600000000;
				while ((unsigned char)pc->phys_mem[ad] != v && now_us() < e) { long c = cpui386_get_cycle(pc->cpu); pc_step(pc); if (cpui386_get_cycle(pc->cpu) == c) skipped += 100; }
				snprintf(out, sizeof out, "%s %ld instructions, %.3f s\n", (unsigned char)pc->phys_mem[ad] == v ? "ok" : "NOT SEEN", cpui386_get_cycle(pc->cpu), now_us() / 1e6);
			}
			else if (!strcmp(line, "until")) {	/* until <s> <text on the text screen> */
				char *what = strchr(arg, ' '), s[2001];
				uint64_t e = now_us() + (uint64_t)atoi(arg) * 1000000;
				int hit = 0;
				while (what && now_us() < e && !hit) {
					run_ms(5);
					int st = (unsigned char)pc->phys_mem[0x44e] | (unsigned char)pc->phys_mem[0x44f] << 8;
					for (int i = 0; i < 2000; i++) { char ch = pc->vga_mem[((st / 2 + i) * 4) & (pc->vga_mem_size - 1)]; s[i] = ch ? ch : ' '; }
					s[2000] = 0;
					hit = strstr(s, what + 1) != NULL;
				}
				snprintf(out, sizeof out, "%s %ld instructions, %.3f s\n", hit ? "ok" : "NOT SEEN", cpui386_get_cycle(pc->cpu), now_us() / 1e6);
			}
			else if (!strcmp(line, "stat")) {
				long c = cpui386_get_cycle(pc->cpu);
				uint64_t t = now_us();
				snprintf(out, sizeof out, "ok instructions %ld, since last %ld in %.2f s = %.2f million a second\n", c, c - cyc0,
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
