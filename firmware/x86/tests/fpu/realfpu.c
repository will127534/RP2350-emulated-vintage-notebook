/* realfpu.c: the vectors of fpugen.h on this PC's own x87. realfpu <out file> <vectors per group> [seed]; 32-bit: build_realfpu.bat
 * Writes the answers, for fputest.c. The code that runs is only what fpugen.h makes: FRSTOR, FPU instructions, FNSAVE. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include "fpugen.h"
static __declspec(align(16)) uint8_t in[108], out[112], mem[128];
static uint32_t axv, esp_save;
static uint8_t *cb;
static void abs32(uint8_t **p, int op, int m, const void *a) { uint32_t x = (uint32_t)(size_t)a; *(*p)++ = op; *(*p)++ = m; memcpy(*p, &x, 4); *p += 4; }
static int run(void)
{
	int f = 0;
	__try { ((void (*)(void))cb)(); } __except (EXCEPTION_EXECUTE_HANDLER) { f = GetExceptionCode(); }
	__asm { fninit }
	__asm { cld }
	return f;
}
int main(int argc, char **argv)
{
	FILE *o = fopen(argv[1], "wb");
	uint32_t n = atoi(argv[2]), seed = argc > 3 ? atoi(argv[3]) : 1, hdr[4] = { 0x46505531, n, seed, NG };
	static uint8_t buf[1 << 16];
	setvbuf(o, (char *)buf, _IOFBF, sizeof buf);
	fwrite(hdr, 4, 4, o);
	cb = VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	for (uint32_t g = 0; g < NG; g++) {
		uint32_t faults = 0, other = 0;
		for (uint32_t i = 0; i < n; i++) {
			Vec v;
			uint16_t a[NW], b[NW], c[NW];
			uint8_t mask[15] = { 0 }, *q = cb;
			int k = 0, f;
			gen(&v, g, i, seed);
			fwrite(&v.len, 1, 12, o); fwrite(&v.op, 2, 1, o); fwrite(v.code, 1, v.len, o); fwrite(v.img, 1, 108, o); fwrite(v.mem, 1, MEMLEN(g), o);
			memcpy(in, v.img, 108); memcpy(mem, v.mem, 128); axv = 0; memset(out, 0, sizeof out);
			*q++ = 0x60;
			*q++ = 0x31; *q++ = 0xc0;			/* xor eax,eax */
			abs32(&q, 0xdd, 0x25, in);
			for (int j = 0; j < v.nfix; j++) { uint32_t x = (uint32_t)(size_t)mem; memcpy(v.code + v.fix[j], &x, 4); }
			uint32_t ip0 = (uint32_t)(size_t)q;
			memcpy(q, v.code, v.len); q += v.len;
			abs32(&q, 0x89, 0x05, &axv);
			abs32(&q, 0xdd, 0x35, out);
			*q++ = 0x61; *q++ = 0xc3;
			f = run();
			start_words(&v, a);
			memcpy(b, out, 108); memcpy(b + 54, mem, 128); b[118] = axv; b[119] = f ? 1 : 0;
			if (f) { memcpy(b, a, 236); faults++; if (f == (int)0xc000001d) other++; if (f == 0xc0000005) other++; }
			else {		/* the pointers as offsets */
				uint32_t ip, dp;
				memcpy(&ip, out + 12, 4); memcpy(&dp, out + 20, 4);
				if (ip) ip = ip - ip0 + 0x100;
				if (dp) dp = dp - (uint32_t)(size_t)mem + 0x200;
				memcpy(b + 6, &ip, 4); memcpy(b + 10, &dp, 4);
			}
			for (int j = 0; j < NW; j++) if (a[j] != b[j]) { mask[j >> 3] |= 1 << (j & 7); c[k++] = b[j]; }
			fwrite(mask, 1, 15, o); fwrite(c, 2, k, o);
		}
		printf("%-10s %u vectors, %u faulted (%u not with an FPU error)\n", gname[g], n, faults, other);
	}
	fclose(o);
	return 0;
}
