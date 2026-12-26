/* cosim: tiny386's PC with either CPU, made repeatable, writing a trace. Its socket-free front end is ours; the devices are tiny386's.
 *   cosim <ini> -n <end> [-o trace] [-c <interval>] [-w A:B:C] [-s] [-M] [-e events] [-x <vt>:<file>] [-i iolog] [-C census] [-S shot]
 * All counts are "vt": instructions run (cpui386_get_cycle) plus instructions skipped in HLT.
 *   -c N       a record at the first quantum at or after every N vt (default 1000000)
 *   -w A:B:C   from A to B a record every C vt instead; C = 1: the CPU is stepped one instruction at a time, a record after each
 *   -s         step one instruction at a time everywhere (records as without)
 *   -H         as -s, and the state after every instruction goes into the running hash (sees a wrong flag that is never used)
 *   -M         no memory hash
 *   -e FILE    input events, see README.md
 *   -x VT:FILE at the first record at or after VT write RAM and VGA memory to FILE and stop
 *   -i FILE    log every port access and VGA memory write made inside the window -w
 *   -C FILE    census of the instructions (only in the census build)
 *   -S FILE    the screen at the end (ppm)
 * Time: get_uticks() = vt at the start of the quantum / IPU. Devices are polled, and interrupts raised, only there. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include "pc.h"

#define QUANTUM 1024          /* instructions between two polls of the devices */
#define IPU 4                 /* instructions a microsecond */
#define EPOCH 1798113600      /* the clock chip at start: 2026-12-24 12:00:00 */

struct rec {
	uint64_t vt, cycle, runhash, memhash, iohash;
	uint32_t eip, eflags, gpr[8], seg[8], cr0, cr2, cr3, gdt_base, gdt_limit, idt_base, idt_limit;
	int32_t irq;              /* vector of the last interrupt taken since the previous record, or -1 */
	uint8_t code[16];         /* bytes at CS:EIP: the next instruction */
};

static uint64_t vt, time_vt;
static bool in_window;
static FILE *iolog;
static uint64_t iohash = 1469598103934665603ull;
static int last_irq = -1;

/* ---- the host's clock, memory and interrupt line, replaced by the linker (--wrap) */
uint32_t get_uticks() { return (uint32_t) (time_vt / IPU); }
time_t __wrap_time(time_t *t) { time_t v = EPOCH + time_vt / IPU / 1000000; if (t) *t = v; return v; }
int __wrap_clock_gettime(clockid_t c, struct timespec *ts)
{
	uint64_t us = time_vt / IPU;
	ts->tv_sec = us / 1000000 + 1000; ts->tv_nsec = us % 1000000 * 1000;
	return 0;
}
int __wrap_usleep(useconds_t u) { return 0; }
void *__wrap_malloc(size_t n) { return calloc(1, n); }   /* some devices leave fields unset */

static bool want_irq;
void __real_cpui386_raise_irq(CPUI386 *cpu);
void __wrap_cpui386_raise_irq(CPUI386 *cpu) { want_irq = true; }
int __real_i8259_read_irq(PicState2 *s);
int __wrap_i8259_read_irq(PicState2 *s)
{
	want_irq = false;     /* the request being taken; i8259_read_irq raises again if there is another */
	return last_irq = __real_i8259_read_irq(s);
}

/* ---- port accesses and VGA memory writes: hashed in order, element by element */
static CPU_CB *cbp, real;
CPUI386 *__real_cpui386_new(int gen, char *mem, int64_t size, CPU_CB **cb);
CPUI386 *__wrap_cpui386_new(int gen, char *mem, int64_t size, CPU_CB **cb)
{
	CPUI386 *c = __real_cpui386_new(gen, mem, size, cb);
	cbp = *cb;
	return c;
}
static inline void ioh(int kind, int size, uint32_t addr, uint32_t val)
{
	iohash = (iohash ^ (((uint64_t) (kind | size << 4 | addr << 8)) << 32 | val)) * 0x9E3779B97F4A7C15ull;
	iohash ^= iohash >> 29;
	if (iolog && in_window) fprintf(iolog, "%llu %s%d %x %x\n", (unsigned long long) vt, kind == 0 ? "in" : kind == 1 ? "out" : "vga", size * 8, addr, val);
}
static uint32_t elem(const uint8_t *p, int size) { return size == 1 ? *p : size == 2 ? *(uint16_t *) p : *(uint32_t *) p; }
static u8 h_r8(void *o, int a) { u8 v = real.io_read8(o, a); ioh(0, 1, a, v); return v; }
static u16 h_r16(void *o, int a) { u16 v = real.io_read16(o, a); ioh(0, 2, a, v); return v; }
static u32 h_r32(void *o, int a) { u32 v = real.io_read32(o, a); ioh(0, 4, a, v); return v; }
static void h_w8(void *o, int a, u8 v) { ioh(1, 1, a, v); real.io_write8(o, a, v); }
static void h_w16(void *o, int a, u16 v) { ioh(1, 2, a, v); real.io_write16(o, a, v); }
static void h_w32(void *o, int a, u32 v) { ioh(1, 4, a, v); real.io_write32(o, a, v); }
static int h_rs(void *o, int a, uint8_t *b, int size, int count)
{
	int n = real.io_read_string(o, a, b, size, count);
	for (int i = 0; i < n; i++) ioh(0, size, a, elem(b + i * size, size));
	return n;
}
static int h_ws(void *o, int a, uint8_t *b, int size, int count)
{
	int n = real.io_write_string(o, a, b, size, count);
	for (int i = 0; i < n; i++) ioh(1, size, a, elem(b + i * size, size));
	return n;
}
static void vgah(uword a, int size, u32 v) { for (int i = 0; i < size; i++) ioh(2, 1, (a + i) & 0xffffff, v >> (8 * i) & 0xff); }
static void h_mw8(void *o, uword a, u8 v) { vgah(a, 1, v); real.iomem_write8(o, a, v); }
static void h_mw16(void *o, uword a, u16 v) { vgah(a, 2, v); real.iomem_write16(o, a, v); }
static void h_mw32(void *o, uword a, u32 v) { vgah(a, 4, v); real.iomem_write32(o, a, v); }
static bool h_mws(void *o, uword a, uint8_t *b, int len)
{
	bool r = real.iomem_write_string(o, a, b, len);
	if (r) for (int i = 0; i < len; i++) vgah(a + i, 1, b[i]);
	return r;
}
static void hook_callbacks(void)
{
	real = *cbp;
	cbp->io_read8 = h_r8; cbp->io_read16 = h_r16; cbp->io_read32 = h_r32;
	cbp->io_write8 = h_w8; cbp->io_write16 = h_w16; cbp->io_write32 = h_w32;
	cbp->io_read_string = h_rs; cbp->io_write_string = h_ws;
	cbp->iomem_write8 = h_mw8; cbp->iomem_write16 = h_mw16; cbp->iomem_write32 = h_mw32;
	cbp->iomem_write_string = h_mws;
}

/* ---- what the PC needs from its front-end */
void *bigmalloc(size_t size) { return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); }
int load_rom(void *phys_mem, const char *file, uword addr, int backward)
{
	FILE *fp = fopen(file, "rb");
	if (!fp) { fprintf(stderr, "load_rom: %s: %s\n", file, strerror(errno)); exit(2); }
	fseek(fp, 0, SEEK_END);
	int len = ftell(fp);
	rewind(fp);
	if (fread((char *) phys_mem + (backward ? addr - len : addr), 1, len, fp) != (size_t) len) exit(2);
	fclose(fp);
	return len;
}
static void redraw(void *opaque, int x, int y, int w, int h) { }

static PC *pc;
static PCConfig conf;
static uint8_t *fb;

static uint64_t hash_mem(const void *p, size_t n)
{
	const uint64_t *q = p;
	uint64_t a = 1, b = 2, c = 3, d = 4;
	const uint64_t k = 0x9E3779B97F4A7C15ull;
	for (size_t i = 0; i < n / 32; i++, q += 4) {
		a = (a ^ q[0]) * k; b = (b ^ q[1]) * k; c = (c ^ q[2]) * k; d = (d ^ q[3]) * k;
		a ^= a >> 32; b ^= b >> 32; c ^= c >> 32; d ^= d >> 32;
	}
	return (((a * k ^ b) * k ^ c) * k ^ d) * k;
}

static int tracefd = -1;
static bool memhash = true;
static uint64_t runhash = 1;

static void get_state(CPUI386_State *s) { memset(s, 0, sizeof *s); cpui386_get_state(pc->cpu, s); }
static uint64_t hash_state(void)   /* everything get_state gives, with room to a multiple of 32 bytes */
{
	union { CPUI386_State s; uint8_t b[128]; } u;
	memset(&u, 0, sizeof u);
	cpui386_get_state(pc->cpu, &u.s);
	u.s.efer = 0;
	return hash_mem(&u, sizeof u);
}
static void fill(struct rec *r)
{
	CPUI386_State s;
	get_state(&s);
	memset(r, 0, sizeof *r);
	r->cycle = cpui386_get_cycle(pc->cpu);
	r->eip = s.ip; r->eflags = s.flags;
	memcpy(r->gpr, s.gpr, sizeof r->gpr);
	for (int i = 0; i < 8; i++) r->seg[i] = s.seg[i] & 0xffff;
	r->cr0 = s.cr0; r->cr2 = s.cr2; r->cr3 = s.cr3;
	r->gdt_base = s.gdt_base; r->gdt_limit = s.gdt_limit; r->idt_base = s.idt_base; r->idt_limit = s.idt_limit;
}
static void put_record(void)
{
	struct rec r;
	if (tracefd < 0) return;
	fill(&r);
	r.vt = vt; r.runhash = runhash; r.iohash = iohash;
	r.irq = last_irq; last_irq = -1;
	if (memhash) r.memhash = hash_mem(pc->phys_mem, pc->phys_mem_size) * 31 + hash_mem(pc->vga_mem, pc->vga_mem_size);
	if (in_window)    /* up to the end of the page, so that this look cannot fault where the CPU would not */
		for (int i = 0; i < 16; i++) {
			if (i && ((r.eip + i) & 0xf) == 0) {   /* (the page is linear, CS bases are at least 16-aligned in V86/real) */
				uint32_t lin = (r.eflags & 0x20000 || !(r.cr0 & 1)) ? r.seg[1] * 16 + r.eip + i : r.eip + i;
				if ((lin & 0xfff) == 0) break;
			}
			if (!cpu_load8(pc->cpu, 1, r.eip + i, &r.code[i])) break;
		}
	if (write(tracefd, &r, sizeof r) != sizeof r) { perror("trace"); exit(2); }
}

/* ---- events: a sorted list of (vt, what) */
struct ev { uint64_t vt; int kind, a, b, c; char *name; };   /* 0 key a down b; 1 mouse a b c; 2 shot */
static struct ev *evs;
static int nev, iev;
static void add_ev(struct ev e) { evs = realloc(evs, (nev + 1) * sizeof e); evs[nev++] = e; }
static int sc_of(int c)   /* US layout: scan code set 1, 0x100 = with Shift */
{
	static const char plain[] = "\x1b" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
	static const char shift[] = "\x1b" "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
	if (c == ' ') return 0x39;
	for (int i = 0; i < 53; i++) {
		if (plain[i] && plain[i] == c) return i + 1;
		if (shift[i] && shift[i] == c) return (i + 1) | 0x100;
	}
	return 0;
}
#define KEYGAP 100000   /* vt between two key movements: 25 ms */
static void read_events(const char *name)
{
	FILE *f = fopen(name, "r");
	char line[1024], what[32];
	if (!f) { perror(name); exit(2); }
	while (fgets(line, sizeof line, f)) {
		unsigned long long at;
		int used = 0;
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || !line[0]) continue;
		if (sscanf(line, "%llu %31s%n", &at, what, &used) < 2) { fprintf(stderr, "bad event: %s\n", line); exit(2); }
		char *arg = line + used;
		if (*arg == ' ') arg++;
		if (!strcmp(what, "key") || !strcmp(what, "down") || !strcmp(what, "up")) {
			int sc = strtol(arg, NULL, 16);
			if (what[0] != 'u') { add_ev((struct ev) { at, 0, sc, 1 }); at += KEYGAP; }
			if (what[0] != 'd') add_ev((struct ev) { at, 0, sc, 0 });
		} else if (!strcmp(what, "type")) {
			for (char *t = arg; *t; t++) {
				int c = *t;
				if (c == '\\' && t[1] == 'n') { c = '\n'; t++; }
				int sc = sc_of(c);
				if (!sc) continue;
				if (sc & 0x100) { add_ev((struct ev) { at, 0, 0x2a, 1 }); at += KEYGAP; }
				add_ev((struct ev) { at, 0, sc & 0xff, 1 }); at += KEYGAP;
				add_ev((struct ev) { at, 0, sc & 0xff, 0 }); at += KEYGAP;
				if (sc & 0x100) { add_ev((struct ev) { at, 0, 0x2a, 0 }); at += KEYGAP; }
			}
		} else if (!strcmp(what, "mouse")) {
			struct ev e = { at, 1 };
			sscanf(arg, "%d %d %d", &e.a, &e.b, &e.c);
			add_ev(e);
		} else if (!strcmp(what, "shot")) {
			struct ev e = { at, 2 };
			e.name = strdup(arg);
			add_ev(e);
		} else { fprintf(stderr, "bad event: %s\n", line); exit(2); }
	}
	fclose(f);
	for (int i = 1; i < nev; i++)   /* stable, by vt */
		for (int j = i; j > 0 && evs[j - 1].vt > evs[j].vt; j--) { struct ev t = evs[j]; evs[j] = evs[j - 1]; evs[j - 1] = t; }
}
static void shot(const char *name)
{
	vga_refresh(pc->vga, pc->redraw, pc->redraw_data, 1);
	FILE *f = fopen(name, "wb");
	if (!f) { perror(name); return; }
	fprintf(f, "P6\n%d %d\n255\n", conf.width, conf.height);
	for (int i = 0; i < conf.width * conf.height; i++) {
		uint8_t *p = fb + i * 4, rgb[3] = { p[2], p[1], p[0] };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

/* the disk images: private copies */
static const char *copy_image(const char *name)
{
	char tmp[] = "/dev/shm/cosim_XXXXXX";
	if (!name || !name[0]) return name;
	int in = open(name, O_RDONLY), out = mkstemp(tmp);
	static char buf[1 << 20];
	ssize_t n;
	if (in < 0 || out < 0) { perror(name); exit(2); }
	while ((n = read(in, buf, sizeof buf)) > 0) if (write(out, buf, n) != n) { perror(tmp); unlink(tmp); exit(2); }
	close(in);
	unlink(tmp);   /* gone when this program ends, however it ends; opened again through /proc */
	sprintf(tmp, "/proc/self/fd/%d", out);
	return strdup(tmp);
}

#ifdef COSIM_CENSUS
void cosim_census_report(FILE *f);
#endif

int main(int argc, char **argv)
{
	uint64_t end = 0, interval = 1000000, wa = 0, wb = 0, wc = 0, xvt = 0, next_rec = 0;
	const char *xfile = NULL, *censusfile = NULL, *shotfile = NULL;
	bool single = false, every = false;
	int o;
	if (argc < 2) { fprintf(stderr, "cosim <ini> -n <end> ... (see cosim.c)\n"); return 2; }
	const char *ini = argv[1];
	optind = 2;
	while ((o = getopt(argc, argv, "n:o:c:w:sHMe:x:i:C:S:")) != -1) switch (o) {
	case 'n': end = strtoull(optarg, NULL, 0); break;
	case 'o': tracefd = open(optarg, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (tracefd < 0) { perror(optarg); return 2; } break;
	case 'c': interval = strtoull(optarg, NULL, 0); break;
	case 'w': { char *p = optarg; wa = strtoull(p, &p, 0); wb = strtoull(p + 1, &p, 0); wc = strtoull(p + 1, &p, 0); break; }
	case 's': single = true; break;
	case 'H': single = every = true; break;
	case 'M': memhash = false; break;
	case 'e': read_events(optarg); break;
	case 'x': { char *p = optarg; xvt = strtoull(p, &p, 0); xfile = p + 1; break; }
	case 'i': iolog = fopen(optarg, "w"); break;
	case 'C': censusfile = optarg; break;
	case 'S': shotfile = optarg; break;
	default: return 2;
	}
	memset(&conf, 0, sizeof conf);
	conf.mem_size = 8 << 20; conf.vga_mem_size = 256 << 10; conf.width = 720; conf.height = 480; conf.cpu_gen = 3;
	if (ini_parse(ini, parse_conf_ini, &conf)) { fprintf(stderr, "bad ini %s\n", ini); return 2; }
	for (int i = 0; i < 2; i++) conf.fdd[i] = copy_image(conf.fdd[i]);
	for (int i = 0; i < 4; i++) conf.disks[i] = copy_image(conf.disks[i]);
	fb = bigmalloc(conf.width * conf.height * 4);
	pc = pc_new(redraw, NULL, fb, &conf);
	hook_callbacks();
	load_bios_and_reset(pc);
	pc->boot_start_time = get_uticks();

	bool stop = false;
	int nofetch = 0;
	while (vt < end && !stop && pc->shutdown_state != 8) {
		/* the start of a quantum: record, input, devices, interrupt line */
		time_vt = vt;
		bool was = in_window;
		in_window = vt >= wa && vt < wb;
		if (in_window && !was) next_rec = vt;
		CPUI386_State s, s1;
		runhash = (runhash ^ hash_state() ^ (iohash << 1) ^ (uint64_t) cpui386_get_cycle(pc->cpu) * 0x100000001b3ull) * 0x9E3779B97F4A7C15ull;
		if (vt >= next_rec) {
			put_record();
			uint64_t iv = in_window ? wc : interval;
			next_rec = (vt / iv + 1) * iv;
			if (xfile && vt >= xvt) { stop = true; break; }
		}
		while (iev < nev && evs[iev].vt <= vt) {
			struct ev *e = &evs[iev++];
			if (e->kind == 0) ps2_put_keycode(pc->kbd, e->b, e->a);
			else if (e->kind == 1) ps2_mouse_event(pc->mouse, e->a, e->b, 0, e->c);
			else shot(e->name);
		}
		if (pc->reset_request) { pc->reset_request = 0; load_bios_and_reset(pc); }
		i8254_update_irq(pc->pit);
		cmos_update_irq(pc->cmos);
		kbd_step(pc->i8042);
		ne2000_step(pc->ne2000);
		i8257_dma_run(pc->isa_dma);
		i8257_dma_run(pc->isa_hdma);
		vga_step(pc->vga);
		if (want_irq) { want_irq = false; __real_cpui386_raise_irq(pc->cpu); }

		uint64_t qend = (vt / QUANTUM + 1) * QUANTUM;
		bool fine = in_window && wc == 1;
		while (vt < qend) {
			long c0 = cpui386_get_cycle(pc->cpu);
			get_state(&s);
			cpui386_step(pc->cpu, fine || single ? 1 : (int) (qend - vt));
			long dc = cpui386_get_cycle(pc->cpu) - c0;
			if (dc < 0 || dc > QUANTUM + 16) { fprintf(stderr, "cosim: step ran %ld instructions at vt %llu\n", dc, (unsigned long long) vt); return 3; }
			vt += dc;
			if (dc == 0) {
				get_state(&s1);
				if (s1.ip == s.ip && s1.seg[1] == s.seg[1] && s1.gpr[4] == s.gpr[4]) { vt = qend; break; }   /* halted: on to the next quantum */
				/* else: an exception while fetching an instruction's first byte; for ever, if the handler cannot be fetched either */
				if (++nofetch > 10000) { fprintf(stderr, "cosim: the guest is stuck: no instruction can be fetched, vt %llu\n", (unsigned long long) vt); stop = true; break; }
			} else nofetch = 0;
			if (every) {
				runhash = (runhash ^ hash_state()) * 0x9E3779B97F4A7C15ull;
				runhash ^= runhash >> 31;
			}
			if (fine && vt < qend) {   /* (at the end of the quantum: recorded above) */
				put_record();
				if (xfile && vt >= xvt) { stop = true; break; }
			}
		}
	}
	if (xfile) {
		FILE *f = fopen(xfile, "wb");
		if (f) { fwrite(pc->phys_mem, 1, pc->phys_mem_size, f); fwrite(pc->vga_mem, 1, pc->vga_mem_size, f); fclose(f); }
	} else {
		in_window = false;
		put_record();   /* the end */
	}
	if (shotfile) shot(shotfile);
#ifdef COSIM_CENSUS
	if (censusfile) { FILE *f = fopen(censusfile, "w"); if (f) { cosim_census_report(f); fclose(f); } }
#endif
	if (iolog) fclose(iolog);
	fprintf(stderr, "cosim: end at vt %llu, %ld instructions, run hash %016llx io hash %016llx\n", (unsigned long long) vt,
		cpui386_get_cycle(pc->cpu), (unsigned long long) runhash, (unsigned long long) iohash);
	return 0;
}
