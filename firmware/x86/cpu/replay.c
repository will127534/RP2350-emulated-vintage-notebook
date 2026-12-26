/* replay.c: run a recording of record.c on the CPU alone and print instructions, host instructions and cycles, and a hash of
 * the final registers and RAM (must be the same for every build). replay <file> [first instruction counted, default 0]
 * Also builds as a freestanding ARM (Thumb-2, Cortex-M33 code) program for Linux: see m33.sh. */
#ifdef BARE
#include "bare.h"
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>
static void *map_file(const char *n)
{
	struct stat st;
	int fd = open(n, O_RDONLY);
	if (fd < 0 || fstat(fd, &st)) { perror(n); exit(1); }
	return mmap(0, st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
}
static void *big(size_t n) { return mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0); }
static int cfd = -1;
static void counters_start(void)
{
	struct perf_event_attr a;
	for (int i = 0; i < 2; i++) {
		memset(&a, 0, sizeof a);
		a.type = 0; a.size = sizeof a;
		a.config = i ? PERF_COUNT_HW_CPU_CYCLES : PERF_COUNT_HW_INSTRUCTIONS;
		a.exclude_kernel = a.exclude_hv = 1;
		a.read_format = PERF_FORMAT_GROUP;
		int fd = syscall(SYS_perf_event_open, &a, 0, -1, i ? cfd : -1, 0);
		if (!i) cfd = fd;
	}
}
static void counters(uint64_t *v)
{
	uint64_t b[3] = { 0 };
	if (cfd >= 0 && read(cfd, b, sizeof b) < 0) cfd = -1;
	v[0] = b[1]; v[1] = b[2];
}
#endif
#include "i386.h"
static const u32 *p;
static u32 slice_no;
static u32 next(void) { return *p++; }
static int irq(void *o) { (void)o; return next(); }
static u8 r8(void *o, int a) { (void)o; (void)a; return next(); }
static u16 r16(void *o, int a) { (void)o; (void)a; return next(); }
static u32 r32(void *o, int a) { (void)o; (void)a; return next(); }
static u8 m8(void *o, uword a) { (void)o; (void)a; return next(); }
static u16 m16(void *o, uword a) { (void)o; (void)a; return next(); }
static u32 m32(void *o, uword a) { (void)o; (void)a; return next(); }
static void w8(void *o, int a, u8 v) { (void)o; (void)a; (void)v; }
static void w16(void *o, int a, u16 v) { (void)o; (void)a; (void)v; }
static void w32(void *o, int a, u32 v) { (void)o; (void)a; (void)v; }
static void n8(void *o, uword a, u8 v) { (void)o; (void)a; (void)v; }
static void n16(void *o, uword a, u16 v) { (void)o; (void)a; (void)v; }
static void n32(void *o, uword a, u32 v) { (void)o; (void)a; (void)v; }
static int is(void *o, int a, uint8_t *b, int size, int count)
{
	(void)o; (void)a; (void)count;
	int n = next();
	if (n > 0) { memcpy(b, p, n * size); p += (n * size + 3) / 4; }
	return n;
}
static int os(void *o, int a, uint8_t *b, int size, int count) { (void)o; (void)a; (void)b; (void)size; (void)count; return next(); }
static bool ms(void *o, uword a, uint8_t *b, int len) { (void)o; (void)a; (void)b; (void)len; return true; }

int main(int argc, char **argv)
{
	if (argc < 2) return 1;
	const u32 *f = map_file(argv[1]);
	long from = argc > 2 ? atol(argv[2]) : 0;
	u32 size = f[1], slices = f[2];
	char *mem = big(size);
	memcpy(mem, f + 3, size);
	p = f + 3 + size / 4;
	CPU_CB *cb;
	CPUI386 *cpu = cpui386_new(3, mem, size, &cb);
	cb->pic_read_irq = irq;
	cb->io_read8 = r8; cb->io_read16 = r16; cb->io_read32 = r32;
	cb->io_write8 = w8; cb->io_write16 = w16; cb->io_write32 = w32;
	cb->io_read_string = is; cb->io_write_string = os;
	cb->iomem_read8 = m8; cb->iomem_read16 = m16; cb->iomem_read32 = m32;
	cb->iomem_write8 = n8; cb->iomem_write16 = n16; cb->iomem_write32 = n32;
	cb->iomem_write_string = ms;
	uint64_t a[2], b[2];
	long c0 = -1;
	counters_start();
	for (slice_no = 0; slice_no < slices; slice_no++) {
		if (c0 < 0 && cpui386_get_cycle(cpu) >= from) { c0 = cpui386_get_cycle(cpu); counters(a); }
		u32 n = next();
		if (n >> 31) cpui386_raise_irq(cpu);
		cpui386_step(cpu, n & 0x7fffffff);
	}
	counters(b);
	long n = cpui386_get_cycle(cpu) - c0;
	CPUI386_State s;
	cpui386_get_state(cpu, &s);
	u32 h = 2166136261u;
	for (unsigned i = 0; i < 8; i++) h = (h ^ s.gpr[i]) * 16777619u;
	h = (h ^ s.ip) * 16777619u; h = (h ^ s.flags) * 16777619u;
	for (u32 i = 0; i < size / 4; i++) h = (h ^ ((u32 *)mem)[i]) * 16777619u;
	u32 ipi = (u32)((b[0] - a[0]) * 100 / (uint64_t)n), cpi = (u32)((b[1] - a[1]) * 100 / (uint64_t)n);
	printf("%ld instructions: host instructions %u.%02u, cycles %u.%02u each; %s, end hash %08x\n", n, (unsigned)ipi / 100, (unsigned)ipi % 100,
	       (unsigned)cpi / 100, (unsigned)cpi % 100, next() == 0xffffffffu ? "recording used up exactly" : "OUT OF STEP WITH THE RECORDING", (unsigned)h);
#ifdef VNB386_ASM_STATS
	{
		extern u32 vnb386_stats[514];
		u32 tot = 0;
		for (int i = 0; i < 512; i++) tot += vnb386_stats[i];
		printf("to C: %u (%u per 1000), enters %u (%u per 1000)\n", (unsigned)tot, (unsigned)((uint64_t)tot * 1000 / cpui386_get_cycle(cpu)),
		       (unsigned)vnb386_stats[512], (unsigned)((uint64_t)vnb386_stats[512] * 1000 / cpui386_get_cycle(cpu)));
		for (int k = 0; k < 48; k++) {
			int b = 0;
			for (int i = 1; i < 512; i++) if (vnb386_stats[i] > vnb386_stats[b]) b = i;
			if (vnb386_stats[b] < 1000) break;
			printf(b < 256 ? " %02x:%u" : " 0f%02x:%u", b & 255, (unsigned)(vnb386_stats[b] / 1000));
			vnb386_stats[b] = 0;
		}
		printf(" (opcode: thousands)\n");
	}
#endif
	return 0;
}
