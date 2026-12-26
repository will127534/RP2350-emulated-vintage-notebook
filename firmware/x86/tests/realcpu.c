/* realcpu.c: the register-only vectors (O_NATIVE) on the x86 processor of the PC itself, against the reference's results.
 * Defined flags and registers must agree; a difference is an error of the reference (or of the mask of undefined flags).
 * 32-bit program: build_realcpu.bat. The code run is what gen.c wrote into the file: arithmetic on registers, nothing else. */
#define VEC_FORMAT_ONLY
#define _CRT_SECURE_NO_WARNINGS
#define __attribute__(x)
#pragma pack(push, 1)
#include "vec.h"
#pragma pack(pop)
#include <windows.h>
static uint32_t r_in[8], r_out[8], fl_in, fl_out, esp_save, esp_v;
static uint8_t *cb;
static void put(uint8_t **p, const void *s, int n) { memcpy(*p, s, n); *p += n; }
static void abs32(uint8_t **p, int op1, int op2, const void *a) { uint32_t v = (uint32_t)(size_t)a; if (op1 >= 0) *(*p)++ = op1; *(*p)++ = op2; put(p, &v, 4); }
int main(int argc, char **argv)
{
	long total = 0, bad = 0, badu = 0, faults = 0;
	cb = VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	for (int a = 1; a < argc; a++) {
		FILE *f = fopen(argv[a], "rb"); if (!f) { printf("cannot read %s\n", argv[a]); return 2; }
		fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f); uint8_t *d = malloc(sz); fread(d, 1, sz, f); fclose(f);
		FileHdr *h = (FileHdr *)d; if (memcmp(h->magic, MAGIC, 8)) { printf("%s: wrong version\n", argv[a]); return 2; }
		EnvRec *env = (EnvRec *)(d + sizeof *h + h->imgsize); uint8_t *v = (uint8_t *)(env + h->nenv), *end = d + sz - h->nname * NAMELEN; char *names = (char *)end;
		long n = 0, fb = 0, idx = 0; int *cnt = calloc(h->nname + 1, 4);
		for (; v < end; v += ((Rec *)v)->len, idx++) {
			Rec *r = (Rec *)v; if (!(r->opt & O_NATIVE) || r->exc != 0xff) continue;
			uint8_t *p = v + sizeof *r; St in = env[r->env].st, want;
			for (int i = 0; i < NF; i++) if (r->inmask >> i & 1) { memcpy(&in.f[i], p, 4); p += 4; }
			want = in; for (int i = 0; i < NF; i++) if (r->outmask >> i & 1) { memcpy(&want.f[i], p, 4); p += 4; }
			if (r->nin != 1 || r->nout || want.f[4] != in.f[4]) continue;
			uint8_t *code = p + 4;
			memcpy(r_in, in.f, 32); fl_in = (in.f[9] & 0xcd5) | 2; esp_v = r_in[4];
			uint8_t *q = cb;
			*q++ = 0x60; *q++ = 0x9c;				/* pushad pushfd */
			abs32(&q, 0x89, 0x25, &esp_save);			/* mov [esp_save],esp */
			abs32(&q, 0xff, 0x35, &fl_in); *q++ = 0x9d;		/* push [fl_in]; popfd */
			for (int i = 0; i < 8; i++) abs32(&q, 0x8b, i << 3 | 5, &r_in[i]);	/* mov r,[..] keeps flags */
			put(&q, code, r->ilen);
			for (int i = 0; i < 8; i++) abs32(&q, 0x89, i << 3 | 5, &r_out[i]);
			abs32(&q, 0x8b, 0x25, &esp_save); *q++ = 0x9c; abs32(&q, 0x8f, 0x05, &fl_out);	/* mov esp,..; pushfd; pop [fl_out] */
			*q++ = 0x9d; *q++ = 0x61; *q++ = 0xc3;
			n++;
			__try { ((void (*)(void))cb)(); } __except (EXCEPTION_EXECUTE_HANDLER) { faults++; if (cnt[r->name]++ < 2) { printf("  %s #%ld faults on the real CPU\n", names + r->name * NAMELEN, idx); } continue; }
			uint32_t fd = (fl_out ^ want.f[9]) & 0xcd5; int rb = memcmp(r_out, want.f, 32) != 0;
			if (rb || fd & ~r->undef) {
				fb++; if (cnt[r->name]++ < 2) {
					printf("  %s #%ld:", names + r->name * NAMELEN, idx); for (int i = 0; i < r->ilen; i++) printf(" %02x", code[i]);
					printf("  in"); for (int i = 0; i < 8; i++) printf(" %08x", in.f[i]); printf(" fl %03x\n     ", fl_in);
					for (int i = 0; i < 8; i++) if (r_out[i] != want.f[i]) printf(" %s reference %08x real %08x", fname[i], want.f[i], r_out[i]);
					printf(" flags reference %03x real %03x (undefined %03x)\n", want.f[9] & 0xfff, fl_out & 0xfff, r->undef); }
			} else if (fd) badu++;
		}
		printf("%-28s %8ld run on the real CPU, %ld differ in something defined\n", argv[a], n, fb); total += n; bad += fb;
		free(d); free(cnt);
	}
	printf("ALL %ld run, %ld differ in something defined, %ld only in undefined flags, %ld faulted\n", total, bad, badu, faults);
	return bad != 0;
}
