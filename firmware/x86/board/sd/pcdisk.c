/* pcdisk.c: see pcdisk.h */
#include <string.h>
#include <stdio.h>
#include "ff.h"
#include "diskio.h"
#include "pcdisk.h"

#ifndef SDCREATE
#define SDCREATE 1
#endif
#define DIR_PATH  "0:/PC"
#define FILE_PATH "0:/PC/WIN31.HDD"
#define LINE	16u			/* sectors in a line of the read cache */
#define LINES_MAX 768u			/* 6 MB */
#define MAPW	8192u			/* words of FatFs' table of a file's pieces: 4095 pieces */
#define CHUNK	128u			/* sectors written at once when the file is made */
#define NEED_MB 80u

pcdisk_stat_t pcdisk_stat;
volatile uint32_t pcdisk_off, pcdisk_create = SDCREATE, pcdisk_ahead = 1, pcdisk_stop;
volatile uint8_t pcdisk_gone;
#define S pcdisk_stat

struct ext { uint32_t lba, card, n; };	/* from sector lba of the disk: n sectors from sector card of the card */
static struct ext *ext, cur;		/* the table, in PSRAM; the piece used last */
static uint32_t n_ext, sig;
static DWORD *linkmap;
static struct pd_name *names;
static uint8_t *cache;			/* lines * LINE sectors */
static uint32_t lines;
static uint16_t tag[LINES_MAX];		/* line number of the disk / lines + 1; 0 = empty */

static void copy(uint8_t *d, const uint8_t *s, uint32_t sectors)
{
	for (uint32_t i = sectors * 128; i; i--, d += 4, s += 4) { uint32_t v; __builtin_memcpy(&v, s, 4); __builtin_memcpy(d, &v, 4); }
}
void pcdisk_park(void)
{
	S.parked = 1;
	S.state = PD_POWER;
	while (pcdisk_stop) {}			/* the supply goes, or the power monitor starts the chip again */
}

/* ---- the file's sectors ---- */
static const struct ext *find(uint32_t lba)
{
	if (lba - cur.lba < cur.n) return &cur;
	uint32_t lo = 0, hi = n_ext;
	while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (ext[m].lba <= lba) lo = m; else hi = m; }
	cur = ext[lo];
	return &cur;
}
/* n sectors in as few card commands as there are pieces. Repeats what fails: a command that broke off half way is simply done again, whole */
static int card_io(uint32_t lba, uint32_t n, uint8_t *b, int write)
{
	while (n) {
		const struct ext *e = find(lba);
		uint32_t off = lba - e->lba, k = e->n - off;
		if (off >= e->n) return 1;
		if (k > n) k = n;
		for (int attempt = 0;; attempt++) {
			uint32_t t = pcdisk_hw_us();
			DRESULT r = write ? disk_write(0, b, e->card + off, k) : disk_read(0, b, e->card + off, k);
			t = pcdisk_hw_us() - t;
			if (write) { S.card_cmds_w++; S.card_sec_w += k; S.us_w += t; if (t > S.max_us_w) S.max_us_w = t; }
			else { S.card_cmds_r++; S.card_sec_r += k; S.us_r += t; if (t > S.max_us_r) S.max_us_r = t; }
			if (r == RES_OK) break;
			S.bad_lba = lba; S.bad_result = r | write << 8;
			if (!pcdisk_hw_in() || pcdisk_hw_was_out()) pcdisk_gone = 1;	/* never start a card again that may be another one: its sectors are not ours */
			if (attempt == 3 || pcdisk_gone) return 1;
			S.retries++;
			if (attempt) { pcdisk_hw_restart(); if (disk_initialize(0) & (STA_NOINIT | STA_NODISK)) return 1; }
		}
		lba += k; b += k * 512; n -= k;
	}
	return 0;
}

/* ---- finding and making the file ---- */
static uint32_t list(const char *path, struct pd_name *to, uint32_t room)
{
	DIR d; FILINFO fi;
	uint32_t n = 0;
	S.fresult = f_opendir(&d, path);
	if (S.fresult != FR_OK) return 0;
	while ((S.fresult = f_readdir(&d, &fi)) == FR_OK && fi.fname[0]) {
		if (n < room) {
			struct pd_name e = { fi.fsize, (uint32_t)fi.fdate << 16 | fi.ftime, fi.fattrib, "" };
			strncpy(e.name, fi.fname, sizeof e.name - 1);
			memcpy(&to[n], &e, sizeof e);
		}
		n++;
	}
	f_closedir(&d);
	return n;
}
/* The pieces of the file, checked: inside the card's data area, together as long as the file, and the same bytes there as FatFs reads. */
static int map_file(FATFS *fs)
{
	FIL f; FILINFO fi;
	uint8_t a[512], b[512];
	UINT got;
	S.stage = 20;
	if ((S.fresult = f_stat(FILE_PATH, &fi)) != FR_OK || (S.fresult = f_open(&f, FILE_PATH, FA_READ)) != FR_OK) return PD_IO;
	S.sectors = f_size(&f) / 512;
	if ((f_size(&f) & 511) || S.sectors < 1000 || f_size(&f) > 0x7fffffff) { f_close(&f); return PD_NOT_A_DISK; }
	linkmap[0] = MAPW; f.cltbl = linkmap;
	S.stage = 21;
	if ((S.fresult = f_lseek(&f, CREATE_LINKMAP)) != FR_OK) { f_close(&f); return PD_IO; }
	f.cltbl = NULL;
	uint32_t lba = 0, h = S.sectors * 31 + ((uint32_t)fi.fdate << 16 | fi.ftime), n = 0;
	S.stage = 22;
	for (DWORD *t = linkmap + 1; lba < S.sectors; t += 2, n++) {
		uint32_t cl = t[1], nc = t[0], len = nc * fs->csize;
		if (!nc || cl < 2 || cl + nc > fs->n_fatent) { f_close(&f); return PD_IO; }
		if (len > S.sectors - lba) len = S.sectors - lba;
		ext[n] = (struct ext){ lba, (uint32_t)fs->database + (cl - 2) * fs->csize, len };
		if ((uint64_t)ext[n].card + len > S.card_sectors) { f_close(&f); return PD_IO; }
		h = (h ^ cl) * 16777619u ^ nc;
		lba += len;
	}
	n_ext = S.extents = n; S.first = ext[0].card; cur.n = 0;
	S.stage = 23;
	for (uint32_t i = 0; i < 9; i++) {		/* the start of the first eight pieces, and the disk's last sector */
		uint32_t l = i < 8 ? i < n ? ext[i].lba : 0 : S.sectors - 1;
		if ((S.fresult = f_lseek(&f, (FSIZE_t)l * 512)) != FR_OK || (S.fresult = f_read(&f, a, 512, &got)) != FR_OK || got != 512 ||
			card_io(l, 1, b, 0) || memcmp(a, b, 512)) { f_close(&f); return PD_IO; }
	}
	f_close(&f);
	sig = h;
	return 0;
}
/* ---- the disk in flash, made larger ----
 * It has 24 MB in clusters of 2 KB; the file gets 64 MB in clusters of 8 KB: DOS counts the free clusters by walking the whole FAT, and Windows asks for that
 * when it starts, so a short FAT is quicker. Every file comes to lie in one piece: the root's files first, then folder after folder, so IO.SYS, the first
 * entry, begins at cluster 2 as MS-DOS's boot sector wants it. Folder entries stay as they are except for the first cluster. Only for a disk made as ours is
 * (x86/ref/make_msdos.py: 16 x 63, one partition at sector 63, MS-DOS's boot sector); any other is copied as it is.
 * test/grow.py does the same another way, for comparison. */
#define BIG	131040u			/* 130 cylinders */
#define SPC1	16u
#define N1	((BIG - 63 - 33) / SPC1)
#define SPF1	((N1 + 2) * 2 / 512 + 1)
#define ROOT1	(64 + 2 * SPF1)
#define OLDC	16384u
static const uint32_t *fmap; static const uint8_t *fdat;
static uint32_t total, spc0, data0, spf0, nclu, next1;		/* sectors of the new disk; the old one; the next free new cluster */
static bool remake;					/* false: a plain copy */
static uint16_t *fat0, *fat1, *start1, *from;		/* old and new FAT; old first cluster -> new; piece of a new cluster (as long as an old one) -> old cluster */
static uint8_t *isdir;					/* old clusters of folders */
static uint32_t g32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t g16(const uint8_t *p) { return p[0] | p[1] << 8; }
static void p32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void p16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void old_sector(uint32_t l, uint8_t *b)
{
	uint32_t lo = 0, hi = fmap[1];
	while (lo < hi) { uint32_t m = (lo + hi) / 2; if (fmap[2 + m] < l) lo = m + 1; else hi = m; }
	if (lo < fmap[1] && fmap[2 + lo] == l) copy(b, fdat + lo * 512, 1); else for (int i = 0; i < 512; i += 4) p32(b + i, 0);
}
/* Is the disk of this very build in flash? A program can be flashed without its disks (build.py's .bin), over somebody else's: never make C: from that */
static bool flash_ok(void)
{
	uint32_t n = fmap[1];
	if (fmap[0] < 1000 || fmap[0] > 4u << 20 || !n || n > fmap[0] || n > 32768 || fmap[2] || fdat[510] != 0x55 || fdat[511] != 0xaa) return false;
	for (uint32_t i = 1; i < n; i++) if (fmap[2 + i] <= fmap[1 + i]) return false;
	return fmap[1 + n] < fmap[0];
}
static uint32_t place(uint32_t c, int dir)		/* one chain; its new first cluster, 0 = something is wrong with it */
{
	uint32_t f = next1, k = 0, r = SPC1 / spc0;
	if (c < 2 || c >= nclu + 2 || start1[c]) return 0;
	start1[c] = f;
	for (uint32_t x = c; x < 0xfff8; x = fat0[x], k++) {
		if (x < 2 || x >= nclu + 2 || k > nclu || f + k / r >= N1 + 2) return 0;
		from[(f - 2) * r + k] = x; isdir[x] = dir;
	}
	next1 = f + (k + r - 1) / r;
	for (uint32_t x = f; x < next1; x++) fat1[x] = x + 1 < next1 ? x + 1 : 0xffff;
	return f;
}
static int walk(uint32_t dir, int depth, uint8_t *b)	/* dir: old first cluster of a folder, 0 = the root. b: a sector */
{
	if (depth > 8) return 0;
	for (int sub = 0; sub < 2; sub++) {		/* files, then folders */
		uint32_t c = dir, i = 0;
		for (;;) {
			uint32_t at = i % 16, s = i / 16;
			if (dir ? s == spc0 : s == 32) { if (!dir) break; c = fat0[c]; if (c >= 0xfff8) break; i = 0; continue; }
			old_sector(dir ? data0 + (c - 2) * spc0 + s : 64 + 2 * spf0 + s, b);	/* again for each entry: going down has used b */
			const uint8_t *e = b + at * 32;
			uint32_t f = g16(e + 26);
			i++;
			if (!e[0]) break;
			if (e[0] == 0xe5 || e[0] == 0x2e || (e[11] & 8) || f < 2 || !(e[11] & 16) != !sub) continue;
			if (!place(f, sub) || (sub && !walk(f, depth + 1, b))) return 0;
		}
	}
	return 1;
}
static void plan(void)
{
	uint8_t m[512], v[512];
	const uint32_t *map = fmap;
	total = 0; remake = false;
	if (!flash_ok()) return;
	total = map[0];
	old_sector(0, m); old_sector(63, v);
	const uint8_t *e = m + 446;
	uint32_t ps = map[0] - 63;
	spc0 = v[13]; spf0 = g16(v + 22); data0 = 96 + 2 * spf0;
	if (map[0] >= 65535 + 63 || e[4] != 4 || g32(e + 8) != 63 || g32(e + 12) != ps || memcmp(v + 11, "\0\2", 2) || memcmp(v + 14, "\1\0\2\0\2", 5) || g16(v + 19) != ps ||
		!spc0 || SPC1 % spc0 || memcmp(v + 54, "FAT16   ", 8) || memcmp(v + 3, "MSDOS5.0", 8)) return;
	for (int i = 16; i < 64; i++) if (e[i]) return;
	nclu = (map[0] - data0) / spc0;
	if (nclu + 2 > OLDC || spf0 * 256 < nclu + 2 || spf0 * 256 > OLDC) return;
	fat0 = (uint16_t *)(cache + 2 * CHUNK * 512); start1 = fat0 + OLDC; fat1 = start1 + OLDC; from = fat1 + SPF1 * 256; isdir = (uint8_t *)(from + BIG);
	for (uint32_t *p = (uint32_t *)fat0; (uint8_t *)p < isdir + OLDC; p++) *p = 0;
	for (uint32_t i = 0; i < spf0; i++) old_sector(64 + i, (uint8_t *)fat0 + i * 512);
	fat1[0] = 0xfff8; fat1[1] = 0xffff; next1 = 2;
	if (!walk(0, 0, m)) return;
	total = BIG; remake = true;
}
static void source(uint32_t l, uint8_t *b)		/* sector l of the disk to be made */
{
	if (!remake || l < 64) old_sector(l, b);
	else if (l < ROOT1) copy(b, (uint8_t *)fat1 + (l - 64) % SPF1 * 512, 1);
	else {
		uint32_t r = SPC1 / spc0, d = l - ROOT1 - 32, c = 0;
		if (l < ROOT1 + 32) old_sector(l - ROOT1 + 64 + 2 * spf0, b);
		else if (d / SPC1 < N1 && (c = from[d / SPC1 * r + d % SPC1 / spc0])) old_sector(data0 + (c - 2) * spc0 + d % spc0, b);
		else memset(b, 0, 512);
		if (l < ROOT1 + 32 || (c && isdir[c])) for (uint8_t *e = b; e < b + 512 && e[0]; e += 32)
			if (e[0] != 0xe5 && !(e[11] & 8) && g16(e + 26) >= 2 && g16(e + 26) < nclu + 2) p16(e + 26, start1[g16(e + 26)]);
	}
	if (!remake) return;
	if (l == 0) {
		uint32_t e = total - 1;
		uint8_t *p = b + 446;
		p[4] = 6; p[5] = e / 63 % 16; p[6] = (e % 63 + 1) | e / 1008 >> 8 << 6; p[7] = e / 1008; p32(p + 12, total - 63);
	} else if (l == 63) { b[13] = SPC1; p16(b + 19, 0); p16(b + 22, SPF1); p32(b + 32, total - 63); }
}
static int zero_sector(const uint8_t *b) { for (int i = 0; i < 512; i++) if (b[i]) return 0; return 1; }
/* The new disk into the file. Sector 0 goes last: a file that begins with zeros is one of ours that was not finished, and is begun again. */
static int fill(void)
{
	uint8_t *w = cache, *r = cache + CHUNK * 512, b[512], b2[512];
	char line[80];
	uint32_t shown = 200;
	S.make_total = total;
	pcdisk_hw_say(0, "386 PC: first start with this SD card");
	pcdisk_hw_say(2, "Making drive C: on the card, once: file WIN31.HDD in the folder PC.");
	pcdisk_hw_say(3, "Nothing else on the card is changed. Please leave the card in.");
	for (uint32_t l = 0; l < total; l += CHUNK) {
		uint32_t n = total - l < CHUNK ? total - l : CHUNK, pc = (uint64_t)l * 100 / total, some = 0;
		if (pc != shown) { snprintf(line, sizeof line, "%3u %% of %u MB", (unsigned)pc, (unsigned)(total / 2048)); pcdisk_hw_say(5, line); shown = pc; }
		if (pcdisk_stop) pcdisk_park();
		for (uint32_t i = 0; i < n; i++) {
			source(l + i, b);
			if (l + i == 0) memset(b, 0, 512);
			some |= !zero_sector(b);
			copy(w + i * 512, b, 1);
		}
		if (card_io(l, n, w, 1)) return PD_IO;
		if (some) {
			if (card_io(l, n, r, 0)) return PD_IO;
			for (uint32_t j = 0; j < n * 128; j++) if (((uint32_t *)w)[j] != ((uint32_t *)r)[j]) { S.bad_lba = l + j / 128; return PD_IO; }
			S.verified += n;
		}
		S.made = l + n;
	}
	source(0, b);
	if (card_io(0, 1, b, 1) || card_io(0, 1, b2, 0) || memcmp(b, b2, 512)) return PD_IO;
	pcdisk_hw_say(5, "Done.                    ");
	return 0;
}
static const char cut_mark[] = "VNB386: drive C: is being written by sdput and is not whole. Run sdput again.";
static int start(FATFS *fs)
{
	FILINFO fi; FIL f; DWORD fre; FATFS *fp;
	uint8_t b[512];
	int r, made = 0;
	if (pcdisk_off) return PD_OFF;
	S.stage = 1;
	pcdisk_hw_fresh();
	if (!pcdisk_hw_in()) return PD_NO_CARD;
	pcdisk_hw_restart();
	S.stage = 2;
	if ((S.fresult = f_mount(fs, "0:", 1)) != FR_OK) return PD_NO_MOUNT;
	LBA_t all = 0;
	if (disk_ioctl(0, GET_SECTOR_COUNT, &all) != RES_OK || all >> 32) return PD_NO_MOUNT;
	plan();			/* writes into the work memory: only now that the card is there */
	S.card_sectors = all; S.fs_type = fs->fs_type; S.cluster = fs->csize;
	S.stage = 3;
	S.n_top = list("0:/", names, 64);
	if (S.fresult != FR_OK) return PD_NO_MOUNT;
	S.stage = 4;
	if ((S.fresult = f_getfree("0:", &fre, &fp)) != FR_OK) return PD_NO_MOUNT;
	S.free_mb = (uint64_t)fre * fs->csize / 2048;
	S.stage = 5;
	S.fresult = f_stat(DIR_PATH, &fi);
	if (S.fresult == FR_OK && !(fi.fattrib & AM_DIR)) return PD_NOT_A_DISK;		/* a file named PC: not ours */
	if (S.fresult == FR_OK) S.n_pc = list(DIR_PATH, names + 64, 16);
	else if (S.fresult != FR_NO_FILE) return PD_NO_MOUNT;
	S.stage = 6;
	S.fresult = f_stat(FILE_PATH, &fi);
	uint32_t have = 0;
	int grow = S.fresult == FR_NO_FILE || S.fresult == FR_NO_PATH;
	if (!grow) {
		if (S.fresult != FR_OK || (fi.fattrib & (AM_DIR | AM_RDO))) return PD_NOT_A_DISK;
		UINT got = 0;
		have = fi.fsize / 512;
		if ((fi.fsize & 511) || fi.fsize >> 31) return PD_NOT_A_DISK;
		if (have && have < total) {	/* shorter, and beginning with zeros: ours, cut off while it was made */
			if ((S.fresult = f_open(&f, FILE_PATH, FA_READ)) == FR_OK) { S.fresult = f_read(&f, b, 512, &got); f_close(&f); }
			if (S.fresult != FR_OK || got != 512) return PD_IO;
		}
		grow = !have || (have < total && zero_sector(b));
	}
	if (grow) {
		if (!pcdisk_create) return PD_NOT_ALLOWED;
		if (!total) return PD_NO_SOURCE;
		if (S.free_mb + have / 2048 < NEED_MB) return PD_FULL;
		S.stage = 7;
		S.fresult = f_mkdir(DIR_PATH);
		if (S.fresult != FR_OK && S.fresult != FR_EXIST) return PD_IO;
		S.stage = 8;		/* its full length in one piece if the card has room for that; else 1 MB at a time. It begins with zeros before the folder entry gets a length */
		if ((S.fresult = f_open(&f, FILE_PATH, FA_READ | FA_WRITE | FA_OPEN_ALWAYS)) != FR_OK) return PD_IO;
		memset(b, 0, 512);
		if (!have && f_expand(&f, (FSIZE_t)total * 512, 1) == FR_OK) {
			UINT put = 0;
			S.fresult = f_write(&f, b, 512, &put);
			if (S.fresult == FR_OK && put != 512) S.fresult = FR_DENIED;
			have = total;
		}
		while (S.fresult == FR_OK && have < total) {
			UINT put = 512;
			if (pcdisk_stop) { f_close(&f); pcdisk_park(); }
			uint32_t next = total - have > 2048 ? have + 2048 : total;
			if (!have) S.fresult = f_write(&f, b, 512, &put);
			if (S.fresult == FR_OK) S.fresult = f_lseek(&f, (FSIZE_t)next * 512);
			if (S.fresult == FR_OK && (put != 512 || f_tell(&f) != (FSIZE_t)next * 512)) S.fresult = FR_DENIED;
			FRESULT c = f_sync(&f);
			if (S.fresult == FR_OK) S.fresult = c;
			have = next;
		}
		FRESULT c = f_close(&f);
		if (S.fresult == FR_OK) S.fresult = c;
		if (S.fresult != FR_OK) return PD_IO;
	}
	if ((r = map_file(fs))) return r;
	S.stage = 9;
	if (card_io(0, 1, b, 0)) return PD_IO;
	if ((S.sectors == total && zero_sector(b)) || pcdisk_create == 2) {
		if (!total || S.sectors != total) return PD_NO_SOURCE;
		if (!pcdisk_create) return PD_NOT_ALLOWED;
		S.stage = 10;
		if (pcdisk_create == 2) pcdisk_create = 1;
		if ((r = fill())) return r;
		made = 1;
		if (card_io(0, 1, b, 0)) return PD_IO;
	}
	S.stage = 11;
	if (!memcmp(b, cut_mark, sizeof cut_mark)) return PD_CUT;
	if (b[510] != 0x55 || b[511] != 0xaa) return PD_NOT_A_DISK;
	S.stage = 12;
	return made ? PD_CREATED : PD_FOUND;
}
uint32_t pcdisk_start(const uint32_t *map, const uint8_t *data, uint8_t *mem, uint32_t mem_size)
{
	FATFS *fs = pcdisk_hw_fs();
	uint32_t t = pcdisk_hw_us();
	memset(&S, 0, sizeof S); memset(tag, 0, sizeof tag);
	linkmap = (DWORD *)mem; ext = (struct ext *)(mem + MAPW * 4); names = (struct pd_name *)(mem + 0x18000); cache = mem + 0x20000;
	lines = (mem_size - 0x20000) / (LINE * 512);
	if (lines > LINES_MAX) lines = LINES_MAX;
	S.list = (uint32_t)(uintptr_t)names;
	pcdisk_gone = 0;
	fmap = map; fdat = data;
	S.state = start(fs);
	f_mount(NULL, "0:", 0);
	S.start_us = pcdisk_hw_us() - t;
	S.magic = 0x4b534450;
	S.card_cmds_r = S.card_sec_r = S.card_cmds_w = S.card_sec_w = S.us_r = S.us_w = S.max_us_r = S.max_us_w = 0;
	return S.state == PD_FOUND || S.state == PD_CREATED ? S.sectors : 0;
}

/* The card was taken out while the PC ran: every disk call fails until the same card is back with the file untouched (same place, length and date:
 * our own writes change none of them, a computer's do). Otherwise DOS would write its old idea of the folders over the new contents. */
static int come_back(void)
{
	FATFS *fs = pcdisk_hw_fs();
	uint32_t old = sig, n = S.sectors;
	if (!pcdisk_hw_in()) return 1;
	pcdisk_gone = 0;
	pcdisk_hw_fresh();
	pcdisk_hw_restart();
	memset(tag, 0, sizeof tag);
	int r = f_mount(fs, "0:", 1) != FR_OK || map_file(fs);
	f_mount(NULL, "0:", 0);
	if (r || sig != old || S.sectors != n) { sig = old; S.sectors = n; pcdisk_gone = 1; return 1; }
	S.back++;
	return 0;
}
struct pcdisk_req pcdisk_req;
void pcdisk_request(void)
{
	uint32_t l = pcdisk_req.lba, n = pcdisk_req.n;
	pcdisk_req.result = (S.state != PD_FOUND && S.state != PD_CREATED) || pcdisk_gone || n > 32 || l >= S.sectors || n > S.sectors - l || card_io(l, n, (uint8_t *)names + 0x4000, 0);
	__sync_synchronize();
	pcdisk_req.go = 0;
}
int pcdisk_io(uint32_t lba, uint32_t n, uint8_t *b, int write)
{
	if (pcdisk_stop) pcdisk_park();
	if (lba >= S.sectors || n > S.sectors - lba) { S.errors++; return 1; }
	if (pcdisk_gone && come_back()) { S.errors++; return 1; }
	if (write) {
		S.writes++; S.sec_written += n;
		int r = card_io(lba, n, b, 1);
		for (uint32_t i = 0; i < n; i++) {		/* the cache follows what the card has */
			uint32_t l = (lba + i) / LINE, s = l % lines;
			if (tag[s] != l / lines + 1) continue;
			if (r) tag[s] = 0; else copy(cache + (s * LINE + (lba + i) % LINE) * 512, b + i * 512, 1);
		}
		if (r) S.errors++; else S.last_write_us = pcdisk_hw_us();
		return r;
	}
	S.reads++; S.sec_read += n;
	while (n) {
		uint32_t l = lba / LINE, s = l % lines, o = lba % LINE, k = LINE - o;
		if (k > n) k = n;
		if (tag[s] != l / lines + 1) {			/* this line and those after it that are wanted and missing, in one command */
			uint32_t m = 1, last = (lba + n - 1) / LINE, end = (S.sectors + LINE - 1) / LINE, max = lines - s;
			uint32_t want = last - l + 1;
			if (want < pcdisk_ahead) want = pcdisk_ahead;
			if (want > end - l) want = end - l;
			if (want > max) want = max;
			while (m < want && tag[s + m] != (l + m) / lines + 1) m++;
			uint32_t c = m * LINE;
			if (c > S.sectors - l * LINE) c = S.sectors - l * LINE;
			for (uint32_t i = 0; i < m; i++) tag[s + i] = 0;
			if (card_io(l * LINE, c, cache + s * LINE * 512, 0)) { S.errors++; return 1; }
			for (uint32_t i = 0; i < m; i++) tag[s + i] = l / lines + 1;
		}
		copy(b, cache + (s * LINE + o) * 512, k);
		lba += k; b += k * 512; n -= k;
	}
	return 0;
}

/* ---- the whole file from and to the Pi ----
 * The probe puts a command into pcdisk_xfer.go and waits for 0. Block sums tell which blocks differ, so only those travel.
 * PX_BEGIN puts a mark into sector 0, PX_FINISH the real sector 0: a disk that was cut off in between is not started (PD_CUT), and sdput can be repeated.
 * The PC goes on afterwards only if nothing was written and it runs from the card; otherwise it stands until the chip is reset: it holds the old disk in its memory,
 * and in flash mode this work memory is where its written sectors lie. */
#define XB	(16u * 512u)
#define XSUMS	16384u			/* blocks: 128 MB */
#define XROOM	256u			/* blocks handed over at once */
#define XRUN	8u			/* blocks in one card command */
struct pcdisk_xfer pcdisk_xfer;
#define X pcdisk_xfer
static uint8_t first[512]; static bool have_first;
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
	static const uint32_t t[16] = { 0, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c };
	uint32_t c = ~0u;
	for (; n; n -= 4, p += 4) {
		uint32_t v; __builtin_memcpy(&v, p, 4);
		c ^= v;
		for (int i = 0; i < 8; i++) c = c >> 4 ^ t[c & 15];
	}
	return ~c;
}
static int put_run(uint32_t lba, uint32_t n, uint8_t *b, uint8_t *v)		/* written, read back, compared; twice if need be */
{
	for (int k = 0; k < 2; k++) {
		if (card_io(lba, n, b, 1) || card_io(lba, n, v, 0)) return 1;
		uint32_t i = 0;
		while (i < n * 128 && ((uint32_t *)b)[i] == ((uint32_t *)v)[i]) i++;
		if (i == n * 128) return 0;
		S.bad_lba = lba + i / 128; S.retries++;
	}
	return 1;
}
int pcdisk_xfer_step(uint32_t cmd)
{
	uint32_t *sums = (uint32_t *)cache, *lst = sums + XSUMS, nb = (S.sectors + 15) / 16;
	uint8_t *v = cache + 0x20000, *d = cache + 0x40000, b[512];
	if (cmd != PX_ENTER && !X.parked) return 99;
	if (cmd != PX_ENTER && (pcdisk_gone || !pcdisk_hw_in() || pcdisk_hw_was_out())) { pcdisk_gone = 1; return 98; }
	X.done = 0;
	switch (cmd) {
	case PX_ENTER: {			/* the file is looked up anew: in flash mode the table of its places is long written over */
		FATFS *fs = pcdisk_hw_fs();
		LBA_t all = 0;
		if (!X.parked) { X.on = S.state == PD_FOUND || S.state == PD_CREATED; X.dirty = 0; }
		X.parked = 1; have_first = false;
		memset(tag, 0, sizeof tag);
		pcdisk_hw_fresh();
		if (!pcdisk_hw_in()) return 98;
		pcdisk_gone = 0;
		pcdisk_hw_restart();
		int r = f_mount(fs, "0:", 1) != FR_OK || disk_ioctl(0, GET_SECTOR_COUNT, &all) != RES_OK || all >> 32;
		uint32_t was = sig;
		if (!r) { S.card_sectors = all; r = map_file(fs); }
		f_mount(NULL, "0:", 0);
		if (r || (X.on && !X.dirty && sig != was)) { X.on = 0; pcdisk_gone = 1; return 1; }	/* another card or file than the PC's: it must not go on */
		if (S.sectors > XSUMS * 16) return 2;
		X.sectors = S.sectors; X.room = XROOM;
		X.sums = (uint32_t)(uintptr_t)sums; X.list = (uint32_t)(uintptr_t)lst; X.data = (uint32_t)(uintptr_t)d;
		return 0;
	}
	case PX_SUMS:
		for (uint32_t i = 0; i < nb; i += XRUN) {
			uint32_t l = i * 16, n = S.sectors - l < XRUN * 16 ? S.sectors - l : XRUN * 16;
			if (pcdisk_stop) pcdisk_park();
			if (card_io(l, n, v, 0)) return 3;
			for (uint32_t k = 0; k * 16 < n; k++) sums[i + k] = crc32(v + k * XB, n - k * 16 < 16 ? (n - k * 16) * 512 : XB);
			X.done = i;
		}
		return 0;
	case PX_BEGIN:
		memset(b, 0, 512); memcpy(b, cut_mark, sizeof cut_mark);
		X.dirty = 1; have_first = false;
		pcdisk_hw_say(0, "Drive C: on the SD card is being written from the Raspberry Pi.");
		pcdisk_hw_say(2, "Please do not switch off and leave the card in.");
		return put_run(0, 1, b, v) ? 4 : 0;
	case PX_READ: case PX_WRITE:		/* n blocks: numbers in the list, bit 31 = all zeros and not handed over; the others one after the other in the data */
		if (X.n > XROOM || (cmd == PX_WRITE && !X.dirty)) return 5;
		for (uint32_t i = 0; i < X.n;) {
			uint32_t at = lst[i], z = at >> 31, m = 1, x = at & 0x7fffffff;
			while (m < XRUN && i + m < X.n && lst[i + m] == at + m) m++;
			if (x + m > nb) return 6;
			uint32_t n = S.sectors - x * 16 < m * 16 ? S.sectors - x * 16 : m * 16;
			uint8_t *p = d + i * XB;
			if (pcdisk_stop) pcdisk_park();
			if (cmd == PX_READ) { if (card_io(x * 16, n, p, 0)) return 3; }
			else {
				if (z) for (uint32_t k = 0; k < n * 128; k++) ((uint32_t *)p)[k] = 0;
				if (!x) { copy(first, p, 1); have_first = true; memset(b, 0, 512); memcpy(b, cut_mark, sizeof cut_mark); copy(p, b, 1); }
				if (put_run(x * 16, n, p, v)) return 4;
			}
			i += m; X.done = i;
		}
		return 0;
	case PX_FINISH:
		if (!have_first) return 7;
		return put_run(0, 1, first, v) ? 4 : 0;
	case PX_LEAVE:
		if (X.dirty || !X.on) return 8;
		X.parked = 0;
		return 0;
	}
	return 9;
}
void pcdisk_service(void)
{
	uint32_t t = pcdisk_hw_us();
	do {
		uint32_t c = X.go;
		if (pcdisk_stop) pcdisk_park();
		if (c) {
			X.result = pcdisk_xfer_step(c);
			__sync_synchronize();
			X.go = 0;
			t = pcdisk_hw_us();
		} else if (pcdisk_hw_us() - t > 60000000u && !X.dirty && X.on) X.parked = 0;	/* the Pi has gone away, nothing was changed: the PC goes on */
	} while (X.parked);
}
