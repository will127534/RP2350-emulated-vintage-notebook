/* Copy of ../tests/runtests.c with the option -m, for the Cortex-M33 build (../asmcheck).
 * runtests.c: replay vector files on the CPU this is linked with, and list what differs from the recorded results.
 *   runtests [-j jobs] [-k failures shown per instruction] [-q] [-s group summary only] [-n name part] [-S] [-i index [-v]] file...
 * -S is for a CPU that checks limits and rights: an extra #TS #NP #SS #GP is then not counted as a failure.
 * Each file is run by `jobs` child processes; a crash, an abort or an endless loop inside the CPU costs one vector. */
#include "vec.h"
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { B_MEM = NF, B_IO, B_CYC, B_PROBE, B_CRASH, B_HANG, B_SETUP, NB };	/* bits of a difference */
static long whytot[NW][4];
enum { C_RUN, C_FAIL, C_UNDEF, C_LAX, C_LAXF, C_UR, C_URF, C_486, C_486F, NC };
static const uint8_t *file; static size_t fsize;
static FileHdr *hdr; static const uint8_t *img; static const EnvRec *envs; static const char *names; static const uint8_t *vecs, *vend;
static int jobs = 4, keep = 3, quiet, sumonly; static int strict; static const char *only; static long one = -1; static int verbose;
static uint8_t *shadow; static int sample = 1;	/* -m K: only every Kth group of 16 vectors */
typedef struct { long at[64], why[64][NW][4]; int32_t cnt[]; } Shared;
static Shared *sh;
static sigjmp_buf jb; static volatile int inrun; static volatile long cur; static long tickv; static int ticks;
static void onsig(int s) { if (inrun) { inrun = 0; siglongjmp(jb, s); } if (s != SIGALRM) _exit(9); }
static void onalrm(int s) { if (tickv == cur) { if (++ticks >= 5) { ticks = 0; onsig(s); } } else { tickv = cur; ticks = 0; } }

/* ---------------------------------------------------------------- text */
static void disasm(char *o, const Rec *r, const uint8_t *c)	/* the generator's name for it and the operand bytes made readable */
{
	static const char *const r16[8] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" }, *const r8[8] = { "al", "cl", "dl", "bl", "ah", "ch", "dh", "bh" };
	static const char *const ea16[8] = { "bx+si", "bx+di", "bp+si", "bp+di", "si", "di", "bp", "bx" };
	const char *n = names + r->name * NAMELEN, *seg = 0;
	int c16 = envs[r->env].c16, os = c16 ? 16 : 32, as = os, i = 0;
	o += sprintf(o, "%s", n);
	for (; i < r->ilen; i++) {
		switch (c[i]) { case 0x66: os = 48 - (c16 ? 16 : 32); continue; case 0x67: as = 48 - (c16 ? 16 : 32); continue; case 0x26: seg = "es:"; continue; case 0x2e: seg = "cs:"; continue; case 0x36: seg = "ss:"; continue;
		case 0x3e: seg = "ds:"; continue; case 0x64: seg = "fs:"; continue; case 0x65: seg = "gs:"; continue; case 0xf0: case 0xf2: case 0xf3: continue; }
		break;
	}
	o += sprintf(o, "  [o%d a%d%s%.2s]", os, as, seg ? " " : "", seg ? seg : "");
	if (!strstr(n, " E") && !strstr(n, ",E") && !strstr(n, " M") && !strstr(n, ",M")) return;
	if (strchr(n, ';')) return;
	i += c[i] == 0x0f ? 2 : 1;
	int m = c[i++], mod = m >> 6, rm = m & 7, reg = (m >> 3) & 7;
	if (mod == 3) { o += sprintf(o, " rm=%s%s reg=%d", strstr(n, "Eb") ? "" : os == 32 && !strstr(n, "Ew") ? "e" : "", strstr(n, "Eb") ? r8[rm] : r16[rm], reg); return; }
	char e[64], *p = e; *p = 0; int dl = 0;
	if (as == 16) { if (mod == 0 && rm == 6) dl = 2; else { p += sprintf(p, "%s", ea16[rm]); dl = mod; } }
	else {
		int base = rm; dl = mod == 1 ? 1 : mod == 2 ? 4 : 0;
		if (rm == 4) { int s = c[i++], x = (s >> 3) & 7; base = s & 7; if (base == 5 && mod == 0) { dl = 4; base = -1; } if (base >= 0) p += sprintf(p, "e%s", r16[base]); if (x != 4) p += sprintf(p, "%se%s*%d", p > e ? "+" : "", r16[x], 1 << (s >> 6)); }
		else if (rm == 5 && mod == 0) dl = 4; else p += sprintf(p, "e%s", r16[base]);
	}
	if (dl) { uint32_t v = 0; memcpy(&v, c + i, dl); if (dl == 1) v = (int8_t)v; sprintf(p, "%s%x", p > e ? "+" : "", as == 16 ? v & 0xffff : v); }
	sprintf(o, " rm=%s[%s] reg=%d", seg ? seg : "", e, reg);
}
static const char *const excn[16] = { "#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM", "#DF", "9", "#TS", "#NP", "#SS", "#GP", "#PF", "15" };
static void statetext(FILE *f, const char *t, const St *s)
{
	fprintf(f, "    %-7s", t); for (int i = 0; i < 8; i++) fprintf(f, " %s=%08x", fname[i], s->f[i]);
	fprintf(f, "\n            eip=%08x eflags=%08x", s->f[F_IP], s->f[F_FL]); for (int i = 0; i < 8; i++) fprintf(f, " %s=%04x", fname[F_SEG + i], s->f[F_SEG + i]);
	fprintf(f, "\n            gdt=%x/%x idt=%x/%x cr0=%08x cr2=%08x cr3=%08x\n", s->f[F_GDTB], s->f[F_GDTL], s->f[F_IDTB], s->f[F_IDTL], s->f[F_CR0], s->f[F_CR2], s->f[F_CR3]);
}
static void sigtext(char *o, uint64_t m, uint32_t fd)
{
	static const char *const bn[NB - NF] = { "MEMORY", "IO", "COUNT", "HIDDEN-SEGMENT", "CRASH", "HANG", "START-STATE-REFUSED" };
	*o = 0;
	for (int i = 0; i < NB; i++) if (m >> i & 1) {
		o += sprintf(o, "%s%s", i && *o ? " " : "", i < NF ? fname[i] : bn[i - NF]); *o++ = ' '; *o = 0;
		if (i == F_FL) { static const struct { int m; const char *n; } fb[] = { { 1, "CF" }, { 4, "PF" }, { 16, "AF" }, { 64, "ZF" }, { 128, "SF" }, { 256, "TF" }, { 512, "IF" }, { 1024, "DF" }, { 2048, "OF" }, { 0x3000, "IOPL" }, { 0x4000, "NT" }, { 0x10000, "RF" }, { 0x20000, "VM" } };
			o--; *o++ = '('; for (int k = 0; k < 13; k++) if (fd & fb[k].m) o += sprintf(o, "%s%s", o[-1] == '(' ? "" : ",", fb[k].n); *o++ = ')'; *o++ = ' '; *o = 0; }
	}
}

/* ---------------------------------------------------------------- one child */
typedef struct { uint16_t name; uint64_t m; uint32_t fd; int n, cls; } Sig;
static Sig *sigs; static int nsigs;
static void addsig(int name, uint64_t m, uint32_t fd, int cls)
{
	for (int i = nsigs - 1; i >= 0 && i > nsigs - 200; i--) if (sigs[i].name == name && sigs[i].m == m && sigs[i].fd == fd && sigs[i].cls == cls) { sigs[i].n++; return; }
	if (nsigs < 60000) { Sig s = { name, m, fd, 1, cls }; sigs[nsigs++] = s; }
}
static void child(int me, long from, FILE *out)
{
	int *shown = calloc(hdr->nname + 1, 4);
	struct sigaction sa; memset(&sa, 0, sizeof sa);
	sa.sa_flags = SA_NODEFER | SA_ONSTACK; sa.sa_handler = onsig;
	static char stk[65536]; stack_t ss = { .ss_sp = stk, .ss_size = sizeof stk }; sigaltstack(&ss, 0);
	sigaction(SIGABRT, &sa, 0); sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGTRAP, &sa, 0);
	sa.sa_handler = onalrm; sigaction(SIGALRM, &sa, 0);
	struct itimerval t = { { 0, 100000 }, { 0, 100000 } }; setitimer(ITIMER_REAL, &t, 0);
	if (!verbose) freopen("/dev/null", "w", stderr);
	new_mem(); shadow = malloc(RAM + SLACK); sigs = malloc(60000 * sizeof(Sig)); new_cpu();
	memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK);
	const uint8_t *v = vecs;
	for (long n = 0; v < vend; n++, v += ((const Rec *)v)->len) {
		if ((n >> 10) % jobs != me || n < from) continue;
		if (one >= 0 && n != one) continue;
		if (sample > 1 && (n >> 4) % sample) continue;
		const Rec *r = (const Rec *)v; const char *nam = names + r->name * NAMELEN;
		if (only && !strstr(nam, only)) continue;
		const uint8_t *p = v + sizeof(Rec);
		St in = envs[r->env].st, want, got;
		sh->at[me] = n; cur = n;
		for (uint32_t m = r->inmask; m; m &= m - 1, p += 4) memcpy(&in.f[__builtin_ctz(m)], p, 4);
		want = in;
		for (uint32_t m = r->outmask; m; m &= m - 1, p += 4) memcpy(&want.f[__builtin_ctz(m)], p, 4);
		const uint8_t *patches = p, *outs; uint32_t h;
		for (int i = 0; i < r->nin; i++) { memcpy(&h, p, 4); memcpy(mem + (h & 0xffffff), p + 4, h >> 24); memcpy(shadow + (h & 0xffffff), p + 4, h >> 24); p += 4 + (h >> 24); }
		outs = p;
		const uint8_t *code = p; if (r->nin) { code = patches; const uint8_t *q = patches; for (int i = 0; i < r->nin; i++) { memcpy(&h, q, 4); code = q + 4; q += 4 + (h >> 24); } }
		uint64_t diff = 0; uint32_t fd = 0; int cyc = 0;
		int sg = sigsetjmp(jb, 1);
		if (!sg) { inrun = 1; cyc = run_state(&in, r->steps, r->opt, r->irq, &got); inrun = 0; }
		int gex = sg ? 0xff : cpui386_get_excno(cpu); uint32_t gerr = sg ? 0 : cpui386_get_excerr(cpu);	/* now: the probe below may fault itself */
		if (sg) { diff = 1ull << (sg == SIGALRM ? B_HANG : B_CRASH); got = in; }
		else if (cyc < 0) diff = 1ull << B_SETUP;
		else {
			for (int i = 0; i < r->nout; i++) { memcpy(&h, p, 4); memcpy(shadow + (h & 0xffffff), p + 4, h >> 24); p += 4 + (h >> 24); }
			for (int i = 0; i < NF; i++) if (got.f[i] != want.f[i]) diff |= 1ull << i;
			fd = got.f[F_FL] ^ want.f[F_FL];
			if ((uint8_t)cyc != r->cycles) diff |= 1ull << B_CYC;
			if (memcmp(mem, shadow, RAM + SLACK)) diff |= 1ull << B_MEM;
			if (nio != r->nio || memcmp(io, p, r->nio * sizeof(IoEv))) diff |= 1ull << B_IO;
		}
		if (diff >> B_SETUP & 1) sg = 1;	/* nothing further to compare */
		const uint8_t *ioev = p; p += r->nio * sizeof(IoEv);
		uint32_t pv[6]; int pm = 0; volatile int probed = 0;
		if (!sg && r->opt & O_PROBE) {
			uint8_t *keepm = 0;
			if (diff >> B_MEM & 1) { keepm = malloc(RAM + SLACK); memcpy(keepm, mem, RAM + SLACK); }
			if (!sigsetjmp(jb, 1)) { inrun = 1; pm = probe(pv); inrun = 0; probed = 1; } else diff |= 1ull << B_CRASH;
			if (probed && (pm != p[24] || memcmp(pv, p, 24))) diff |= 1ull << B_PROBE;
			if (keepm) { memcpy(mem, keepm, RAM + SLACK); free(keepm); }
			else if (!(diff >> B_MEM & 1)) { memcpy(mem, shadow, RAM + SLACK); }
		}
		int32_t *c = sh->cnt + ((long)me * hdr->nname + r->name) * NC;	/* each child has its own counters */
		c[C_RUN]++;
		int undefonly = diff == 1ull << F_FL && !(fd & ~(uint32_t)r->undef);
		int cls = r->opt & O_POST486 ? C_486 : r->opt & O_UNDEF ? C_UR : r->opt & O_LAX ? C_LAX : 0;
		if (strict && diff && !sg && !cls && r->exc != gex && gex >= 10 && gex <= 13) cls = C_LAX;	/* -S: refused by a check that REF has not */
		if (cls) c[cls]++;
		if (r->why < NW) { sh->why[me][r->why][0]++; if (r->why && r->man != 0xfe) sh->why[me][r->why][3]++; if (diff && !undefonly) sh->why[me][r->why][1]++; if (r->why && r->man != 0xfe && !sg && gex == r->man && (r->man == 0xff || r->man == 6 || r->man == 1 || gerr == r->manerr)) sh->why[me][r->why][2]++; }
		if (diff) { if (undefonly) c[C_UNDEF]++; else c[cls ? cls + 1 : C_FAIL]++; }
		if (diff) addsig(r->name, diff, fd, undefonly ? C_UNDEF : cls);
		if ((diff && !undefonly && !cls && shown[r->name] < keep) || one >= 0) {
			char d[256], s[512]; shown[r->name]++;
			disasm(d, r, code); sigtext(s, diff, fd);
			fprintf(out, "%d %ld\n  #%ld %s, %s:", r->name, n, n, d, envs[r->env].name); for (int i = 0; i < r->ilen; i++) fprintf(out, " %02x", code[i]);
			fprintf(out, "\n    DIFFERENT: %s%s\n", diff ? s : "nothing", r->steps > 1 ? r->opt & O_SLICE ? " (one step call of several instructions)" : " (several instructions)" : "");
			if (r->steps > 1 || r->opt & O_IRQ) fprintf(out, "    steps %d%s\n", r->steps, r->opt & O_IRQ ? ", interrupt raised before" : "");
			statetext(out, "start", &in);
			if (r->why && r->why < NW) fprintf(out, "    (the reference is no 386 here: %s)\n", whyname[r->why]);
			if (r->exc != 0xff) fprintf(out, "    expected: exception %s, error code %x\n", excn[r->exc & 15], r->excerr);
			for (int i = 0; i < NF; i++) if (diff >> i & 1) fprintf(out, "    %-7s expected %08x got %08x\n", fname[i], want.f[i], got.f[i]);
			if (diff >> B_CYC & 1) fprintf(out, "    count   expected %d got %d\n", r->cycles, cyc);
			if (one >= 0) { statetext(out, "want", &want); statetext(out, "got", &got); }
			if (r->nin > 1 || one >= 0) { const uint8_t *q = patches; fprintf(out, "    memory set:"); for (int i = 0; i < r->nin; i++) { memcpy(&h, q, 4); if (q + 4 != code && i < 14) { fprintf(out, " %05x=", h & 0xffffff); for (uint32_t k = 0; k < h >> 24 && k < 12; k++) fprintf(out, "%02x", q[4 + k]); } q += 4 + (h >> 24); } fprintf(out, "\n"); }
			if (diff >> B_MEM & 1) { int k = 0; fprintf(out, "    memory (address: start expected got):"); for (int i = 0; i < RAM + SLACK && k < 16; i++) if (mem[i] != shadow[i]) { fprintf(out, " %05x:%02x %02x", i, shadow[i], mem[i]); k++; } fprintf(out, "   (expected, got)\n"); }
			if (diff >> B_IO & 1) { for (int w = 0; w < 2; w++) { fprintf(out, "    io %s (%d):", w ? "got" : "expected", w ? nio : r->nio); for (int i = 0; i < (w ? nio : r->nio) && i < 6; i++) { IoEv e; memcpy(&e, w ? (const uint8_t *)&io[i] : ioev + i * sizeof e, sizeof e); fprintf(out, " %s%s%d %x=%x", e.kind & 32 ? "mem" : "", e.kind & 16 ? "out" : "in", (e.kind & 15) * 8, e.addr, e.val); } fprintf(out, "\n"); } }
			if (diff >> B_PROBE & 1) { fprintf(out, "    dword at offset 2000 of es cs ss ds fs gs: expected"); for (int i = 0; i < 6; i++) { uint32_t x; memcpy(&x, p + i * 4, 4); if (p[24] >> i & 1) fprintf(out, " %08x", x); else fprintf(out, " fault"); } fprintf(out, ", got"); for (int i = 0; i < 6; i++) if (pm >> i & 1) fprintf(out, " %08x", pv[i]); else fprintf(out, " fault"); fprintf(out, "\n"); }
			fprintf(out, "\f");
		}
		if (sg || diff >> B_MEM & 1 || diff >> B_CRASH & 1 || (r->opt & O_PROBE)) { memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK); }
		else {
			const uint8_t *q = patches;
			for (int i = 0; i < r->nin + r->nout; i++) { memcpy(&h, q, 4); uint32_t a = h & 0xffffff, l = h >> 24; memcpy(mem + a, img + a, l); memcpy(shadow + a, img + a, l); q += 4 + l; }
		}
		if (sg || diff >> B_CRASH & 1) new_cpu();
		else if (r->opt & O_IRQ) { cpui386_delete(cpu); new_cpu(); }
		(void)outs;
	}
	sh->at[me] = -1;
	for (int i = 0; i < nsigs; i++) fprintf(out, "%d -1\n%d %llx %x %d\f", sigs[i].name, sigs[i].n, (unsigned long long)sigs[i].m, sigs[i].fd, sigs[i].cls);
	fclose(out);
	_exit(0);
}

/* ---------------------------------------------------------------- one file */
typedef struct { int name; long idx; char *text; } Item;
static int cmpitem(const void *a, const void *b) { const Item *x = a, *y = b; return x->name != y->name ? x->name - y->name : x->idx < y->idx ? -1 : x->idx > y->idx; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static long tot[NC];
static int runfile(const char *fn)
{
	int fd = open(fn, O_RDONLY); struct stat st;
	if (fd < 0 || fstat(fd, &st) || st.st_size < (long)sizeof(FileHdr)) { fprintf(stderr, "cannot read %s\n", fn); return 2; }
	fsize = st.st_size; file = mmap(0, fsize, PROT_READ, MAP_PRIVATE, fd, 0); close(fd);
	hdr = (FileHdr *)file; if (memcmp(hdr->magic, MAGIC, 8)) { fprintf(stderr, "%s: not a vector file of this version\n", fn); return 2; }
	img = file + sizeof(FileHdr); envs = (const EnvRec *)(img + hdr->imgsize); names = (const char *)(file + fsize - (long)hdr->nname * NAMELEN); vecs = (const uint8_t *)(envs + hdr->nenv); vend = (const uint8_t *)names;
	sh = mmap(0, sizeof(Shared) + 4l * NC * hdr->nname * jobs, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (!hdr->nvec) { fprintf(stderr, "%s is not finished\n", fn); return 2; }
	double t0 = now(); int nj = jobs; char tmp[64][64]; pid_t pid[64]; int restarts = 0;
	for (int j = 0; j < nj; j++) { sprintf(tmp[j], "/dev/shm/rt_%d_%d", getpid(), j); FILE *f = fopen(tmp[j], "w"); fflush(stdout); if (!(pid[j] = fork())) child(j, 0, f); fclose(f); }
	for (int left = nj; left;) {	/* a child that dies in spite of its own nets is started again behind the vector that killed it */
		int ws; pid_t p = wait(&ws), j; for (j = 0; j < nj && pid[j] != p; j++) ;
		if (j == nj) continue;
		if (sh->at[j] < 0 || ++restarts > 200) { left--; continue; }
		long at = sh->at[j]; FILE *f = fopen(tmp[j], "a"); fprintf(f, "-1 %ld\n  #%ld killed the test process\n\f", at, at); fflush(f);
		if (!(pid[j] = fork())) child(j, at + 1, f); fclose(f);
	}
	double dt = now() - t0;
	Item *it = 0; int n = 0; char *line = 0; size_t cap = 0;
	for (int j = 0; j < nj; j++) { FILE *f = fopen(tmp[j], "r"); while (getdelim(&line, &cap, '\f', f) > 0) { Item x; int off = 0; if (sscanf(line, "%d %ld\n%n", &x.name, &x.idx, &off) < 2) continue; x.text = strdup(line + off); if (!(n & 1023)) it = realloc(it, (n + 1024) * sizeof *it); it[n++] = x; } fclose(f); unlink(tmp[j]); }
	qsort(it, n, sizeof *it, cmpitem);
	for (long j = 1; j < jobs; j++) for (long i = 0; i < (long)hdr->nname * NC; i++) sh->cnt[i] += sh->cnt[j * hdr->nname * NC + i];
	long s[NC] = { 0 }; for (uint32_t i = 0; i < hdr->nname; i++) for (int k = 0; k < NC; k++) s[k] += sh->cnt[i * NC + k];
	for (int k = 0; k < NC; k++) tot[k] += s[k];
	for (int j = 0; j < jobs; j++) for (int k = 0; k < NW; k++) for (int q = 0; q < 4; q++) whytot[k][q] += sh->why[j][k][q];
	const char *b = strrchr(fn, '/'); b = b ? b + 1 : fn; char g[32]; snprintf(g, sizeof g, "%.*s", (int)strcspn(b, "."), b);
	printf("%-8s %8ld run  %8ld passed %7ld FAILED | undefined flags only %7ld | failed but not counted: undefined result %ld of %ld, reference no 386 %ld of %ld, 486+ %ld of %ld | %.1f s%s%s\n",
		g, s[C_RUN], s[C_RUN] - s[C_FAIL] - s[C_UNDEF] - s[C_LAXF] - s[C_URF] - s[C_486F], s[C_FAIL], s[C_UNDEF], s[C_URF], s[C_UR], s[C_LAXF], s[C_LAX], s[C_486F], s[C_486], dt, restarts ? " (test process died)" : "", s[C_RUN] != hdr->nvec && !only && sample == 1 && one < 0 ? " INCOMPLETE" : "");
	if (!sumonly) for (int i = 0; i < n;) {
		int nm_ = it[i].name; char tx[512];
		if (nm_ < 0) { printf("%s", it[i++].text); continue; }
		int32_t *c = sh->cnt + nm_ * NC; int bad = c[C_FAIL], e = i; while (e < n && it[e].name == nm_) e++;
		if (bad || !quiet) printf("  %-28s %7d run %7d failed %6d undefined-only %s\n", names + nm_ * NAMELEN, c[C_RUN], c[C_FAIL], c[C_UNDEF], c[C_LAXF] + c[C_URF] + c[C_486F] ? "(and some not counted)" : "");
		/* kinds of difference, merged over the children */
		Sig m[400]; int nm2 = 0;
		for (int k = i; k < e; k++) if (it[k].idx == -1) { Sig x; unsigned long long mm; sscanf(it[k].text, "%d %llx %x %d", &x.n, &mm, &x.fd, &x.cls); x.m = mm; int q; for (q = 0; q < nm2; q++) if (m[q].m == x.m && m[q].fd == x.fd && m[q].cls == x.cls) { m[q].n += x.n; break; } if (q == nm2 && nm2 < 400) m[nm2++] = x; }
		if (bad || !quiet) for (int r = 0; r < 6; r++) { int best = -1; for (int q = 0; q < nm2; q++) if (m[q].n && (best < 0 || m[q].n > m[best].n)) best = q; if (best < 0) break; sigtext(tx, m[best].m, m[best].fd); printf("      %6d x %s%s\n", m[best].n, tx, m[best].cls == C_UNDEF ? "[undefined]" : m[best].cls == C_LAX ? "[reference no 386]" : m[best].cls == C_UR ? "[undefined result]" : m[best].cls == C_486 ? "[486+]" : ""); m[best].n = 0; }
		int k2 = 0; for (int k = i; k < e; k++) if (it[k].idx >= 0 && k2++ < keep) fputs(it[k].text, stdout);
		i = e;
	}
	munmap((void *)file, fsize);
	return s[C_FAIL] != 0;
}
int main(int argc, char **argv)
{
	int o, rc = 0;
	while ((o = getopt(argc, argv, "j:k:qsSn:i:vm:")) != -1) switch (o) {
	case 'j': jobs = atoi(optarg); break; case 'k': keep = atoi(optarg); break; case 'q': quiet = 1; break; case 's': sumonly = 1; break; case 'S': strict = 1; break; case 'n': only = optarg; break; case 'i': one = atol(optarg); break; case 'v': verbose = 1; break; case 'm': sample = atoi(optarg); break;
	default: return 2; }
	if (jobs < 1 || jobs > 64) jobs = 4;
	double t = now(); int files = argc - optind;
	for (; optind < argc; optind++) { int r = runfile(argv[optind]); if (r > rc) rc = r; }
	if (files > 1) printf("%-8s %8ld run  %8ld passed %7ld FAILED | undefined flags only %7ld | not counted: undefined result %ld of %ld, reference no 386 %ld of %ld, 486+ %ld of %ld | %.1f s\n", "ALL", tot[C_RUN],
		tot[C_RUN] - tot[C_FAIL] - tot[C_UNDEF] - tot[C_LAXF] - tot[C_URF] - tot[C_486F], tot[C_FAIL], tot[C_UNDEF], tot[C_URF], tot[C_UR], tot[C_LAXF], tot[C_LAX], tot[C_486F], tot[C_486], now() - t);
	for (int k = 1; k < NW; k++) if (whytot[k][0]) printf("  reference no 386: %-73s %6ld vectors, this CPU does something else in %ld, the manual's exception in %ld of the %ld that record it\n", whyname[k], whytot[k][0], whytot[k][1], whytot[k][2], whytot[k][3]);
	return rc;
}
