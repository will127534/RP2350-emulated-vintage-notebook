/* pcbench : vnb386's PC on a Linux computer, driven over a socket (one command a line, one line back), like ../ref/refbench2.c.
 *   pcbench [-p port] [-m MB] [-fda img] [-fdb img] [-hda img] [-hdb img] [-ro] [-c] [-vga rom | -novga]
 *           [-mips n | -rt] [-step n] [-post n] [-fpu] [-com port] [-bat state]
 *   -mips n   the machine's clock is made from the instruction count, n instructions a microsecond (default 20): the same
 *             commands give the same run every time. While the CPU is in HLT the clock jumps to the next event.
 *   -rt       the machine's clock is real time
 *   -com <port>  COM1 is there and hangs on this TCP port of this computer (a fake modem, comtest/modem.py); a build with PC_COM1
 *   -c        boot the hard disk first;  -ro  floppies read-only
 * Commands:
 *   shot <file.ppm> | wait <ms of the machine's time> | run <instructions>
 *   key <sc> | down <sc> | up <sc> | type <text, \n = Enter> | mouse <dx> <dy> <buttons>
 *   lat k <sc> | lat m <dx> <dy>   key down or mouse movement: microseconds until the picture changes
 *   text              the text screen as text (80 x 25), lines joined with |
 *   until <s> <text>  run until the text is on the text screen, at most s seconds; says when
 *   mark <hex addr> <value>   run until that byte of memory has the value; instructions so far
 *   save <file>       registers, memory and video memory, to compare two runs (cmp)
 *   wav <file> | wav -     what the PC plays from now on into the file; end it (sndwav.h; built with -DPC_SOUND=1)
 *   bat <percent> [bat|ac|chg] [minutes] | apm     the battery the PC sees (also option -bat); idle calls and rest since the last look (built with -DPC_APM=1)
 *   com               COM1: what the guest has set, bytes, interrupts (a build with PC_COM1)
 *   stat | log | ports | regs | peek <hex addr> <n> | fd <image or -> | reset | quit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "i386.h"
#include "vnbpc.h"
#include "video_ref.h"
#if PC_SOUND
#include "sndwav.h"
#endif
#if PC_APM
#include "apmbench.h"		/* -bat and the commands bat, apm */
#endif

#ifdef PC_COM1
int com_sock_open(int port);	/* com_sock.c */
void uart_show(char *s);
#endif
#define W 720
#define H 480
extern const uint8_t vgafont16[];
static uint8_t fb[W * H * 4], vram[256 << 10];
static pc_config cfg;
static int fds[PC_DISKS] = { -1, -1, -1, -1 };
static int realtime, step = 512;
static double mips = 20;
static uint64_t skipped, t_start;
static long last_c; static uint64_t total_c;	/* cpui386_get_cycle may be 32 bits wide */

static uint64_t host_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
static uint64_t cycles(void)
{
	if (!pc_cpu()) return 0;
	long c = pc_cycles();
	total_c += (unsigned long)(c - last_c);
	last_c = c;
	return total_c;
}
static uint64_t clock_us(void) { return realtime ? host_us() - t_start : (uint64_t)(cycles() / mips) + skipped; }
uint32_t get_uticks(void) { return clock_us(); }		/* for the stand-in VGA */

static int disk_io(int u, uint32_t lba, uint32_t n, uint8_t *buf, int write)
{
	ssize_t want = (ssize_t)n * 512, r = write ? pwrite(fds[u], buf, want, (off_t)lba * 512) : pread(fds[u], buf, want, (off_t)lba * 512);
	return r != want;
}
static uint32_t disk_open(int u, const char *f, int ro)
{
	if (fds[u] >= 0) close(fds[u]);
	fds[u] = open(f, ro ? O_RDONLY : O_RDWR);
	struct stat st;
	if (fds[u] < 0 || fstat(fds[u], &st)) { perror(f); return 0; }
	cfg.disk_readonly[u] = ro;
	return st.st_size / 512;
}
static int drawn;
static void one(int n)
{
	uint32_t idle = pc_run(n);
	if (idle) { if (realtime) usleep(idle > 1000 ? 1000 : idle); else skipped += idle; }
	if (cfg.video.draw(cfg.video.ctx, 0)) drawn = 1;
#if PC_SOUND
	wav_drain(clock_us());
#endif
}
static void run_ms(unsigned ms) { uint64_t end = clock_us() + (uint64_t)ms * 1000; do one(step); while (clock_us() < end); }
static void key(int sc, int down) { pc_key(sc, down); run_ms(25); }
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
		int c = *t, sc;
		if (c == '\\' && t[1] == 'n') { c = '\n'; t++; }
		if (!(sc = sc_of(c))) continue;
		if (sc & 0x100) key(0x2a, 1);
		key(sc & 0xff, 1); key(sc & 0xff, 0);
		if (sc & 0x100) key(0x2a, 0);
	}
}
static void shot(const char *name)
{
	cfg.video.draw(cfg.video.ctx, 1);
	run_ms(40);
	cfg.video.draw(cfg.video.ctx, 1);
	FILE *f = fopen(name, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (int i = 0; i < W * H; i++) { uint8_t rgb[3] = { fb[i * 4 + 2], fb[i * 4 + 1], fb[i * 4] }; fwrite(rgb, 1, 3, f); }
	fclose(f);
}
/* text screen from the stand-in's own memory (planes 0 and 1 are bytes 0 and 1 of every 4) */
static int screen(char *out)
{
	int start = cfg.mem[0x44e] | cfg.mem[0x44f] << 8, n = 0;
	for (int r = 0; r < 25; r++) {
		int e = n;
		for (int c = 0; c < 80; c++) {
			uint8_t ch = vram[((start / 2 + r * 80 + c) * 4) & (sizeof vram - 1)];
			out[n++] = ch >= 32 && ch < 127 ? ch : ch ? '#' : ' ';
			if (out[n - 1] != ' ') e = n;
		}
		n = e;
		out[n++] = '|';
	}
	while (n > 1 && out[n - 2] == '|') n--;
	out[n] = 0;
	return n;
}

int main(int argc, char **argv)
{
	int port = 7094, mb = 8, novga = 0;
	const char *rom = "../vgabios.bin", *im[PC_DISKS] = { 0 };
	int ro = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "-rt")) realtime = 1;
		else if (!strcmp(a, "-ro")) ro = 1;
		else if (!strcmp(a, "-c")) cfg.boot_hd_first = 1;
		else if (!strcmp(a, "-post")) cfg.post_screen = atoi(argv[++i]);	/* the start-up screen: 1 at once, 2 with the count */
		else if (!strcmp(a, "-novga")) novga = 1;
		else if (!strcmp(a, "-fpu")) cfg.fpu = 1;		/* the core must be built with VNB386_FPU=1 */
		else if (i + 1 >= argc) { fprintf(stderr, "%s?\n", a); return 1; }
		else if (!strcmp(a, "-p")) port = atoi(argv[++i]);
		else if (!strcmp(a, "-m")) mb = atoi(argv[++i]);
		else if (!strcmp(a, "-fda")) im[0] = argv[++i];
		else if (!strcmp(a, "-fdb")) im[1] = argv[++i];
		else if (!strcmp(a, "-hda")) im[2] = argv[++i];
		else if (!strcmp(a, "-hdb")) im[3] = argv[++i];
		else if (!strcmp(a, "-vga")) rom = argv[++i];
		else if (!strcmp(a, "-mips")) mips = atof(argv[++i]);
#ifdef PC_COM1
		else if (!strcmp(a, "-com")) { if (com_sock_open(atoi(argv[++i]))) return 1; }
#endif
#if PC_APM
		else if (!strcmp(a, "-bat")) bat_set(argv[++i]);
#endif
		else if (!strcmp(a, "-step")) step = atoi(argv[++i]);
		else { fprintf(stderr, "%s?\n", a); return 1; }
	}
	for (int u = 0; u < PC_DISKS; u++) if (im[u] && !(cfg.disk_sectors[u] = disk_open(u, im[u], ro && u < PC_HD0))) return 1;
	t_start = host_us();
	cfg.mem_size = mb << 20;
	cfg.mem = mmap(NULL, cfg.mem_size + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	static uint8_t vrom[65536];
	if (!novga) {
		int f = open(rom, O_RDONLY);
		cfg.vga_rom_size = f < 0 ? 0 : read(f, vrom, sizeof vrom);
		if (!cfg.vga_rom_size) { perror(rom); return 1; }
		cfg.vga_rom = vrom;
	}
	cfg.font16 = vgafont16;
	cfg.cpu_gen = 3;
	cfg.now_us = clock_us;
	cfg.disk_io = disk_io;
	cfg.rtc_secs = realtime ? (uint32_t)(time(NULL) - 315532800) : 1482483600u;	/* fixed date in repeatable runs */
	video_ref_init(&cfg.video, vram, sizeof vram, fb, W, H);
#if PC_SOUND
	wav_init();
#endif
	pc_init(&cfg);

	int ls = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { perror("bind"); return 1; }
	fcntl(ls, F_SETFL, O_NONBLOCK);

	static char line[4096], out[32768];
	uint64_t c0 = 0, h0 = host_us();
	for (;;) {
		int cs = accept(ls, NULL, NULL);
		/* with the clock from the instruction count nothing runs between commands, so runs are repeatable */
		if (cs < 0) { if (realtime) run_ms(2); else usleep(2000); continue; }
		int n = 0, r;
		char ch;
		if (realtime) fcntl(cs, F_SETFL, O_NONBLOCK);
		while ((r = read(cs, &ch, 1)) != 0) {
			if (r < 0) { if (!realtime) break; run_ms(2); continue; }
			if (ch != '\n') { if (n < (int)sizeof line - 1) line[n++] = ch; continue; }
			line[n] = 0; n = 0;
			strcpy(out, "ok\n");
			char *arg = strchr(line, ' ');
			if (arg) *arg++ = 0; else arg = "";
			if (!strcmp(line, "wait")) run_ms(atoi(arg));
			else if (!strcmp(line, "run")) { uint64_t e = cycles() + strtoull(arg, NULL, 0); while (cycles() < e) one(step); }
			else if (!strcmp(line, "shot")) shot(arg);
			else if (!strcmp(line, "type")) type(arg);
			else if (!strcmp(line, "key")) { int sc = strtol(arg, NULL, 16); key(sc, 1); key(sc, 0); }
			else if (!strcmp(line, "down")) key(strtol(arg, NULL, 16), 1);
			else if (!strcmp(line, "up")) key(strtol(arg, NULL, 16), 0);
			else if (!strcmp(line, "mouse")) { int dx = 0, dy = 0, b = 0; sscanf(arg, "%d %d %d", &dx, &dy, &b); pc_mouse(dx, dy, b); run_ms(20); }
#if PC_SOUND
			else if (!strcmp(line, "wav")) wav_cmd(arg, clock_us(), out);
#endif
#if PC_APM
			else if (!strcmp(line, "bat")) bat_set(arg);
			else if (!strcmp(line, "apm")) apm_show(out, clock_us(), cycles());
#endif
			else if (!strcmp(line, "reset")) pc_reset();
			else if (!strcmp(line, "lat")) {	/* lat k <sc> | lat m <dx> <dy>: a key down or a mouse movement; time until the picture changes */
				int a = 0, b = 0;
				if (*arg == 'k') sscanf(arg, "k %x", (unsigned *)&a); else sscanf(arg, "m %d %d", &a, &b);
				extern unsigned vnb_every __attribute__((weak));	/* apmtest/build.sh: the picture looked at after every slice, not 60 times a second */
				if (&vnb_every) vnb_every = 0;
				one(step);
				uint64_t t = clock_us();
				if (*arg == 'k') pc_key(a, 1); else pc_mouse(a, b, 0);
				for (drawn = 0; !drawn && clock_us() - t < 1000000; ) one(step);
				sprintf(out, "ok %d us\n", (int)(clock_us() - t));
				if (*arg == 'k') pc_key(a, 0);
				if (&vnb_every) vnb_every = 16667;
			}
			else if (!strcmp(line, "text")) { int k = screen(out); out[k] = '\n'; out[k + 1] = 0; }
			else if (!strcmp(line, "until")) {
				char *what = strchr(arg, ' ');
				static char s[4096];
				uint64_t e = clock_us() + (uint64_t)atoi(arg) * 1000000, h = host_us();
				int hit = 0;
				if (what) for (what++; !(hit = (screen(s), strstr(s, what) != NULL)) && clock_us() < e && host_us() - h < 80000000; ) run_ms(5);
				sprintf(out, "%s at %.3f s, %llu instructions, %.2f s of the host\n", hit ? "ok" : "NOT SEEN", clock_us() / 1e6,
					(unsigned long long)cycles(), (host_us() - h) / 1e6);
			}
			else if (!strcmp(line, "mark")) {
				unsigned ad = 0, v = 0;
				sscanf(arg, "%x %u", &ad, &v);
				uint64_t e = clock_us() + 600000000;
				while (cfg.mem[ad] != v && clock_us() < e) one(step);
				const pc_counters *k = pc_get_counters();
				sprintf(out, "%s %llu instructions, %.3f s, bios calls %u, irqs %u\n", cfg.mem[ad] == v ? "ok" : "NOT SEEN", (unsigned long long)cycles(), clock_us() / 1e6, k->bios_calls, k->irqs);
			}
			else if (!strcmp(line, "stat")) {
				const pc_counters *k = pc_get_counters();
				uint64_t c = cycles(), h = host_us();
				int m = sprintf(out, "ok time %.3f s, instructions %llu (+%llu, %.1f M/s of the host), bios calls %u (retries %u), irqs %u, port in %u out %u, "
					"disk calls r %u w %u, sectors r %u w %u; calls:", clock_us() / 1e6, (unsigned long long)c, (unsigned long long)(c - c0),
					(c - c0) / (double)(h - h0 + 1), k->bios_calls, k->bios_retries, k->irqs, k->port_reads, k->port_writes,
					k->disk_reads, k->disk_writes, k->sectors_read, k->sectors_written);
				static const char *nm[] = { "10", "13", "14", "15", "16", "17", "1a", "touch", "09", "74", "19", "post" };
				for (int i = 0; i < PC_BIOS_PORTS; i++) if (k->bios_by_service[i]) m += sprintf(out + m, " %s:%u", nm[i], k->bios_by_service[i]);
				if (pc_fpu_stat.on) m += sprintf(out + m, "; fpu instructions %u, errors %u", *pc_fpu_stat.ops, pc_fpu_stat.errors);
				sprintf(out + m, "; state %u bytes\n", pc_state_bytes());
				c0 = c; h0 = h;
			}
			else if (!strcmp(line, "log")) {
				pc_log_entry e;
				int m = 0;
				for (int i = 0; pc_log_get(i, &e); i++)
					m += sprintf(out + m, "%c %04x x%u last %04x first at %04x:%04x; ", e.kind, e.key, e.count, e.val, e.cs, e.ip);
				strcpy(out + m, "\n");
			}
#ifdef PC_COM1
			else if (!strcmp(line, "com")) uart_show(out);
#endif
#ifdef PC_PORTSTAT
			else if (!strcmp(line, "ports")) {	/* accesses of each port since the last time */
				extern uint32_t pc_portstat[2][0x400];
				int m = 0;
				for (int d = 0; d < 2; d++) for (int i = 0; i < 0x400; i++)
					if (pc_portstat[d][i]) { m += sprintf(out + m, "%s %03x:%u ", d ? "out" : "in", i, pc_portstat[d][i]); pc_portstat[d][i] = 0; }
				strcpy(out + m, "\n");
			}
#endif
			else if (!strcmp(line, "regs")) {
				CPUI386_State s;
				cpui386_get_state(pc_cpu(), &s);
				sprintf(out, "cs:ip %04x:%08x ax %08x cx %08x dx %08x bx %08x sp %08x bp %08x si %08x di %08x es %04x ss %04x ds %04x fl %08x cr0 %08x cr3 %08x\n",
					s.seg[1], s.ip, s.gpr[0], s.gpr[1], s.gpr[2], s.gpr[3], s.gpr[4], s.gpr[5], s.gpr[6], s.gpr[7], s.seg[0], s.seg[2], s.seg[3], s.flags, s.cr0, s.cr3);
			}
			else if (!strcmp(line, "peek")) {
				unsigned ad = 0, k = 16;
				sscanf(arg, "%x %u", &ad, &k);
				int m = 0;
				for (unsigned i = 0; i < k && i < 4096 && ad + i < cfg.mem_size; i++) m += sprintf(out + m, "%02x ", cfg.mem[ad + i]);
				strcpy(out + m, "\n");
			}
			else if (!strcmp(line, "save")) {
				CPUI386_State s;
				FILE *f = fopen(arg, "wb");
				cfg.video.draw(cfg.video.ctx, 1);	/* brings vram up to date */
				memset(&s, 0, sizeof s);
				cpui386_get_state(pc_cpu(), &s);
				if (f) { fwrite(&s, sizeof s, 1, f); fwrite(cfg.mem, 1, cfg.mem_size, f); fwrite(vram, 1, sizeof vram, f); fclose(f); }
			}
			else if (!strcmp(line, "fd")) pc_disk_changed(PC_FD0, cfg.disk_sectors[0] = *arg == '-' ? 0 : disk_open(0, arg, ro));
			else if (!strcmp(line, "quit")) { r = write(cs, out, strlen(out)); return 0; }
			else strcpy(out, "what?\n");
			if (write(cs, out, strlen(out)) < 0) break;
		}
		close(cs);
	}
}
