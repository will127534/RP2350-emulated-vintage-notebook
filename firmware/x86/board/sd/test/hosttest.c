/* hosttest.c: pcdisk.c and FatFs on a card that is a file. build: gcc -O2 -g -w -DPCDISK_HOST_MKFS=1 -DFF_FS_NORTC=1 -I.. -o hosttest hosttest.c ../pcdisk.c ../ff.c ../ffunicode.c
 * hosttest <fat32|exfat> <hd.map> <hd.dat> [seed [roomy]]: other files on the card, holes between them; nothing allowed: not one write; the file made; every byte
 * of it and of the others compared; random disk calls with card errors against a model; power lost after the n-th sector written, for many n; card out and back. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <fcntl.h>
#include <unistd.h>
#include "ff.h"
#include "diskio.h"
#include "../pcdisk.h"
#define CARD (460u * 2048u)			/* 460 MB */
#define SECT 131040u
static uint8_t *card;
static long writes_left = -1, sect_w, fail_every, calls;
static jmp_buf dead;
static int in = 1, watch;
static FATFS fs, *chk = &fs;
static uint32_t us;
static uint8_t *okw;				/* sectors that may be written once the file exists */
DSTATUS disk_status(BYTE p) { return 0; }
DSTATUS disk_initialize(BYTE p) { return in ? 0 : STA_NOINIT; }
DRESULT disk_read(BYTE p, BYTE *b, LBA_t s, UINT n)
{
	if (!in) return RES_NOTRDY;
	if (s + n > CARD) { puts("READ BEYOND CARD"); exit(1); }
	if (fail_every && ++calls % fail_every == 0) { memset(b, 0xee, n * 256); return RES_ERROR; }
	memcpy(b, card + s * 512, n * 512); return RES_OK;
}
DRESULT disk_write(BYTE p, const BYTE *b, LBA_t s, UINT n)
{
	if (!in) return RES_NOTRDY;
	if (s + n > CARD) { puts("WRITE BEYOND CARD"); exit(1); }
	int bad = fail_every && ++calls % fail_every == 0;
	for (UINT i = 0; i < n; i++) {
		if (bad && i == n / 2) return RES_ERROR;
		if (writes_left == 0) longjmp(dead, 1);
		if (writes_left > 0) writes_left--;
		if (watch && !okw[s + i]) { printf("WRITE OUTSIDE THE FILE: %lu\n", (unsigned long)(s + i)); exit(1); }
		sect_w++;
		memcpy(card + (s + i) * 512, b + i * 512, 512);
	}
	return RES_OK;
}
DRESULT disk_ioctl(BYTE p, BYTE c, void *v) { if (c == GET_SECTOR_COUNT) *(LBA_t *)v = CARD; if (c == GET_BLOCK_SIZE) *(DWORD *)v = 1; return RES_OK; }
bool pcdisk_hw_in(void) { return in; }
static int swapped;
bool pcdisk_hw_was_out(void) { return swapped; }
void pcdisk_hw_fresh(void) { swapped = 0; }
void pcdisk_hw_restart(void) {}
uint32_t pcdisk_hw_us(void) { return us++; }
void *pcdisk_hw_fs(void) { static FATFS f; return &f; }
void pcdisk_hw_say(int l, const char *t) {}
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s (state %u stage %u fresult %u)\n", __LINE__, #c, pcdisk_stat.state, pcdisk_stat.stage, pcdisk_stat.fresult); exit(1); } } while (0)

static void *load(const char *n) { FILE *f = fopen(n, "rb"); fseek(f, 0, 2); long l = ftell(f); rewind(f); uint8_t *b = malloc(l); fread(b, 1, l, f); fclose(f); return b; }
static uint32_t hash_file(const char *n, uint64_t *size)
{
	FIL f; static uint8_t b[65536]; UINT g; uint32_t h = 2166136261u;
	CHECK(f_open(&f, n, FA_READ) == FR_OK);
	*size = f_size(&f);
	do { CHECK(f_read(&f, b, sizeof b, &g) == FR_OK); for (UINT i = 0; i < g; i++) h = (h ^ b[i]) * 16777619u; } while (g);
	f_close(&f); return h;
}
static struct { char n[40]; uint64_t s; uint32_t h; } was[400]; static int n_was;
static void others(int store)
{
	DIR d; FILINFO fi; int i = 0;
	CHECK(f_mount(chk, "0:", 1) == FR_OK && f_opendir(&d, "0:/") == FR_OK);
	while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
		if (fi.fattrib & AM_DIR) { CHECK(!store && !strcmp(fi.fname, "PC")); continue; }
		uint64_t s; char p[60]; sprintf(p, "0:/%s", fi.fname);
		uint32_t h = hash_file(p, &s);
		if (store) { strcpy(was[i].n, fi.fname); was[i].s = s; was[i].h = h; } else CHECK(!strcmp(was[i].n, fi.fname) && was[i].s == s && was[i].h == h);
		i++;
	}
	if (store) n_was = i; else CHECK(i == n_was);
	f_mount(NULL, "0:", 0);
}
static void put(const char *n, uint32_t kb)
{
	FIL f; UINT p; static uint8_t b[32768];
	CHECK(f_open(&f, n, FA_CREATE_NEW | FA_WRITE) == FR_OK);
	for (uint32_t i = 0; i < kb; i += 32) { for (int j = 0; j < 32768; j++) b[j] = rand(); CHECK(f_write(&f, b, kb - i < 32 ? (kb - i) * 1024 : 32768, &p) == FR_OK); }
	CHECK(f_close(&f) == FR_OK);
}
static uint8_t *model, *mem;
static uint32_t *map; static uint8_t *dat;
static void same(void)				/* the file as FatFs reads it = model */
{
	FIL f; static uint8_t b[65536]; UINT g; uint32_t o = 0;
	CHECK(f_mount(chk, "0:", 1) == FR_OK && f_open(&f, "0:/PC/WIN31.HDD", FA_READ) == FR_OK && f_size(&f) == (FSIZE_t)SECT * 512);
	do { CHECK(f_read(&f, b, sizeof b, &g) == FR_OK); for (UINT i = 0; i < g; i++) if (b[i] != model[o + i]) { printf("sector %u byte %u: %02x, should be %02x\n", (o + i) / 512, (o + i) % 512, b[i], model[o + i]); exit(1); } o += g; } while (g);
	f_close(&f); f_mount(NULL, "0:", 0);
}
static uint32_t begin(void) { return pcdisk_start(map, dat, mem, 7 << 20); }
int main(int c, char **v)
{
	int ex = !strcmp(v[1], "exfat");
	map = load(v[2]); dat = load(v[3]); srand(c > 4 ? atoi(v[4]) : 1);
	card = calloc(CARD, 512); okw = calloc(CARD, 1); mem = calloc(7, 1 << 20); model = calloc(SECT, 512);
	fread(model, 512, SECT, fopen("want.img", "rb"));	/* made by grow.py, another program */
	MKFS_PARM o = { ex ? FM_EXFAT : FM_FAT32, 0, 0, 0, ex ? 32768 : 4096 }; static uint8_t wk[65536];
	CHECK(f_mkfs("0:", &o, wk, sizeof wk) == FR_OK && f_mount(chk, "0:", 1) == FR_OK);
	put("0:/Apps.img", 32768); 
	for (int i = 0; i < 300; i++) { char n[40]; sprintf(n, "0:/hole %d.bin", i); put(n, 32 + rand() % 1000); }
	put("0:/Bad Apple.img", 100000);
	if (c <= 5) { DWORD fre; FATFS *p; f_getfree("0:", &fre, &p); put("0:/tail.bin", fre * p->csize / 2 - 1024); }	/* only the holes are free; a 5th argument: the end of the card too */
	for (int i = 0; i < 300; i++) if (rand() % 6) { char n[40]; sprintf(n, "0:/hole %d.bin", i); f_unlink(n); }
	f_mount(NULL, "0:", 0);
	others(1);
	uint8_t *before = malloc((size_t)CARD * 512); memcpy(before, card, (size_t)CARD * 512);
	/* nothing allowed */
	sect_w = 0; pcdisk_create = 0; CHECK(begin() == 0 && pcdisk_stat.state == PD_NOT_ALLOWED && sect_w == 0);
	printf("card: %u entries, %u MB free, cluster %u sectors, type %u; not one sector written so far\n", pcdisk_stat.n_top, pcdisk_stat.free_mb, pcdisk_stat.cluster, pcdisk_stat.fs_type);
	in = 0; CHECK(begin() == 0 && pcdisk_stat.state == PD_NO_CARD); in = 1;
	pcdisk_create = 1;
	/* another disk in flash than the program's: nothing made */
	dat += 4096; CHECK(begin() == 0 && pcdisk_stat.state == PD_NO_SOURCE && sect_w == 0); dat -= 4096;
	/* made in one go */
	CHECK(begin() == SECT && pcdisk_stat.state == PD_CREATED); long all = sect_w;
	printf("made: %ld sectors written, %u pieces, %u read back\n", all, pcdisk_stat.extents, pcdisk_stat.verified);
	same(); others(0);
	sect_w = 0; CHECK(begin() == SECT && pcdisk_stat.state == PD_FOUND && sect_w == 0);
	/* disk calls; from here only the file's own sectors may change */
	struct ext { uint32_t lba, card, n; } *e = (void *)(mem + 32768); uint32_t sum = 0;
	for (uint32_t i = 0; i < pcdisk_stat.extents; i++) { memset(okw + e[i].card, 1, e[i].n); sum += e[i].n; } CHECK(sum == SECT);
	watch = 1; static uint8_t b[256 * 512 + 8];
	for (int pass = 0; pass < 2; pass++) {
		fail_every = pass ? 37 : 0; pcdisk_ahead = pass ? 3 : 1;
		for (int i = 0; i < 200000; i++) {
			uint32_t n = rand() % 8 ? 1 + rand() % 16 : 1 + rand() % 255, near = rand() % 4000, l = rand() % 3 ? near : rand() % SECT; uint8_t *p = b + rand() % 4;
			if (l + n > SECT) l = SECT - n;
			if (rand() % 3 == 0) { for (uint32_t j = 0; j < n * 512; j += 4) *(uint32_t *)(p + j) = rand(); CHECK(!pcdisk_io(l, n, p, 1)); memcpy(model + l * 512, p, n * 512); }
			else { CHECK(!pcdisk_io(l, n, p, 0)); CHECK(!memcmp(p, model + l * 512, n * 512)); }
		}
	}
	fail_every = 0;
	printf("400,000 disk calls right; %u card commands repeated, %u errors; %u sectors asked for, %u read from the card\n", pcdisk_stat.retries, pcdisk_stat.errors, pcdisk_stat.sec_read, pcdisk_stat.card_sec_r);
	CHECK(pcdisk_io(SECT - 1, 2, b, 0) && pcdisk_io(SECT, 1, b, 1));
	same(); others(0);
	/* the whole file over the probe: 300 blocks changed here and there, blocks emptied; card errors; cut off; from flash mode; another card in between */
	{
		uint8_t *cz = mem + 0x20000; uint32_t *sum = (void *)cz, *lst = sum + 16384; uint8_t *data = cz + 0x40000; int cuts = 0;
		uint8_t *old = malloc(SECT * 512ul), *new = malloc(SECT * 512ul), *keep = malloc((size_t)CARD * 512);
#define SEND(from) do { CHECK(!pcdisk_xfer_step(PX_BEGIN)); for (uint32_t i = 0; i < nd; i += 256) { uint32_t m = nd - i < 256 ? nd - i : 256; \
			for (uint32_t j = 0; j < m; j++) { uint32_t x = dif[i + j]; int z = 1; for (int q = 0; q < 8192; q++) if (from[x * 8192ul + q]) { z = 0; break; } \
				lst[j] = x | (uint32_t)z << 31; if (z) memset(data + j * 8192, 0xa5, 8192); else memcpy(data + j * 8192, from + x * 8192ul, 8192); } \
			pcdisk_xfer.n = m; CHECK(!pcdisk_xfer_step(PX_WRITE)); } CHECK(!pcdisk_xfer_step(PX_FINISH)); } while (0)
		model[510] = 0x55; model[511] = 0xaa; CHECK(!pcdisk_io(0, 1, model, 1));	/* the random calls wrote over it */
		for (int round = 0; round < 40; round++) {
			static uint32_t dif[8190]; uint32_t nd = 0;
			memcpy(old, model, SECT * 512ul); memcpy(new, model, SECT * 512ul);
			for (uint32_t x = 0; x < 8190; x++) if (!x || rand() % 27 == 0 || (x > 3000 && x < 3100)) { dif[nd++] = x; if (x) { if (rand() % 3) for (int q = 0; q < 8192; q++) new[x * 8192ul + q] = rand(); else memset(new + x * 8192ul, 0, 8192); } }
			CHECK(begin() == SECT); if (round & 1) { memset(mem, 0x55, 7 << 20); pcdisk_stat.state = PD_OFF; }	/* flash mode: the work memory is somebody else's */
			CHECK(!pcdisk_xfer_step(PX_ENTER) && pcdisk_xfer.sectors == SECT); fail_every = round % 4 == 3 ? 41 : 0; CHECK(!pcdisk_xfer_step(PX_SUMS));
			for (uint32_t x = 0; x < 8190; x += 7) { uint32_t cr = ~0u; for (int q = 0; q < 8192; q++) { cr ^= old[x * 8192ul + q]; for (int k = 0; k < 8; k++) cr = cr >> 1 ^ (cr & 1 ? 0xedb88320 : 0); } CHECK(sum[x] == ~cr); }
			long w0 = sect_w;
			if (round < 30) {
				if (!setjmp(dead)) { writes_left = 1 + rand() % (nd * 16); fail_every = 0; SEND(new); CHECK(!"cut"); }
				writes_left = -1; cuts++; pcdisk_xfer.parked = 0;
				CHECK(begin() == 0 && pcdisk_stat.state == PD_CUT);			/* not started, not made anew */
				CHECK(!pcdisk_xfer_step(PX_ENTER) && !pcdisk_xfer_step(PX_SUMS));
			}
			SEND(new); fail_every = 0; CHECK(pcdisk_xfer_step(PX_LEAVE) == 8);
			if (round == 5) { memcpy(keep, card, (size_t)CARD * 512); swapped = 1; fail_every = 1; pcdisk_xfer.n = 1; lst[0] = 5; CHECK(pcdisk_xfer_step(PX_WRITE) == 98); fail_every = 0; CHECK(!memcmp(keep, card, (size_t)CARD * 512) && pcdisk_gone); }
			pcdisk_xfer.parked = 0; memcpy(model, new, SECT * 512ul); CHECK(begin() == SECT); same();
		}
		CHECK(!pcdisk_xfer_step(PX_ENTER) && !pcdisk_xfer_step(PX_SUMS)); pcdisk_xfer.n = 3; lst[0] = 0; lst[1] = 1; lst[2] = 8189; CHECK(!pcdisk_xfer_step(PX_READ) && !memcmp(data, model, 16384) && !memcmp(data + 16384, model + 8189 * 8192ul, 8192));
		CHECK(pcdisk_xfer_step(PX_WRITE) == 5 && !pcdisk_xfer_step(PX_LEAVE) && !pcdisk_xfer.parked);
		for (int i = 0; i < 2000; i++) { uint32_t l = rand() % (SECT - 20); CHECK(!pcdisk_io(l, 20, b, 0) && !memcmp(b, model + l * 512ul, 20 * 512)); }
		others(0); printf("40 transfers of the whole file, %d of them cut off and sent again: right\n", cuts); free(old); free(new); free(keep);
	}
	/* out and back; then back with the file changed elsewhere */
	pcdisk_gone = 1; in = 0; CHECK(pcdisk_io(0, 1, b, 0)); in = 1; CHECK(!pcdisk_io(0, 1, b, 0) && pcdisk_stat.back == 1 && !memcmp(b, model, 512));
	watch = 0; { FIL f; UINT g; CHECK(f_mount(chk, "0:", 1) == FR_OK && f_open(&f, "0:/PC/WIN31.HDD", FA_READ | FA_WRITE) == FR_OK); f_lseek(&f, f_size(&f)); f_write(&f, b, 512, &g); f_close(&f); f_mount(NULL, "0:", 0); }
	pcdisk_gone = 1; CHECK(pcdisk_io(0, 1, b, 0) && pcdisk_io(0, 1, b, 1) && pcdisk_stat.back == 1);
	/* power lost while the file is made */
	fread(model, 512, SECT, fopen("want.img", "rb"));
	int again = 0, tests = 0;
	for (long k = 0; k < all; k += k < 1500 ? 1 + k / 40 : all / 25) {
		memcpy(card, before, (size_t)CARD * 512); writes_left = k; tests++;
		if (!setjmp(dead)) { begin(); CHECK(!"power lost"); }
		writes_left = -1; 
		uint32_t r = begin();
		if (r != SECT) { printf("cut after %ld sectors: state %u stage %u fresult %u\n", k, pcdisk_stat.state, pcdisk_stat.stage, pcdisk_stat.fresult); again++; }
		else if (tests % 6 == 0) same();
		others(0);
	}
	printf("%d cuts while making it: %d not finished at the next start; the other %d files the same bytes every time\n", tests, again, n_was);
	/* a file that is not ours */
	memcpy(card, before, (size_t)CARD * 512); f_mount(chk, "0:", 1); f_mkdir("0:/PC"); put("0:/PC/WIN31.HDD", 2000); f_mount(NULL, "0:", 0); sect_w = 0;
	CHECK(begin() == 0 && pcdisk_stat.state == PD_NOT_A_DISK && sect_w == 0);
	{ FILE *f = fopen("made.img", "wb"); memcpy(card, before, (size_t)CARD * 512); begin(); CHECK(f_mount(chk, "0:", 1) == FR_OK); FIL g; UINT n; f_open(&g, "0:/PC/WIN31.HDD", FA_READ); while (f_read(&g, b, 65536, &n) == FR_OK && n) fwrite(b, 1, n, f); fclose(f); }
	puts("ALL GOOD"); return 0;
}
