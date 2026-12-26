/* replay <log> [-o dir] [-opt n] [-every n] [-time]: feeds a recorded log to the reference's VGA and to vnbvga and compares:
 * every value the guest read, video memory and the colour picture at each frame mark; and that the 1-bit picture kept up
 * to date from the change flags is the same as one drawn from nothing. -o: pictures of the frames (r_ reference, b_ 1 bit).
 * -every n: also bring the 1-bit picture up to date after every n records. -time: how long each VGA takes for the traffic. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "refglue.h"
#include "../vnbvga.h"
#define W 800
#define H 600
static uint32_t now;
uint32_t get_uticks() { return now; }
void *pci_register_device() { return 0; }
void pci_register_bar() {}
static double sec(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static uint32_t clock_of(void *a) { (void)a; return now; }
static vnbvga_t v, v2;
static uint32_t fb[W * H], mine[W * H], vr[0x10000];
static uint8_t rv[0x40000], bits[H * 100], fresh[H * 100];

static void both_start(VGAState *s, const snap_t *t, const uint8_t *vram)
{
	ref_set(s, t);
	memcpy(ref_vram(s), vram, 0x40000);
	vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
	vnbvga_set_clock(&v, clock_of, 0);
	memcpy(vr, vram, 0x40000);
	/* through the ports, so that everything derived from them is right */
	vnbvga_out(&v, 0x3c2, t->msr | 1);
	for (int i = 0; i < 8; i++) { vnbvga_out(&v, 0x3c4, i); vnbvga_out(&v, 0x3c5, t->sr[i]); }
	for (int i = 0; i < 16; i++) { vnbvga_out(&v, 0x3ce, i); vnbvga_out(&v, 0x3cf, t->gr[i]); }
	memcpy(v.cr, t->cr, 25);
	vnbvga_in(&v, 0x3da);
	for (int i = 0; i < 21; i++) { vnbvga_out(&v, 0x3c0, i); vnbvga_out(&v, 0x3c0, t->ar[i]); }
	memcpy(v.dac, t->dac, 768);
	for (int i = 0; i < 768; i++) v.dac[i] &= 63;
	v.sr_index = t->sr_index; v.gr_index = t->gr_index; v.cr_index = t->cr_index; v.ar_index = t->ar_index; v.ar_flip = t->ar_flip;
	v.fcr = t->fcr; v.dac_mask = t->dac_mask; v.dac_state = t->dac_state; v.dac_sub = t->dac_sub; v.dac_rd = t->dac_rd; v.dac_wr = t->dac_wr;
	memcpy(v.dac_tmp, t->dac_tmp, 3);
	v.latch = t->latch;
	vnbvga_out(&v, 0x3c2, t->msr);
	v.force = 1;
}
static void ppm(const char *dir, char k, const char *nm, const uint32_t *p)
{
	char f[300]; snprintf(f, sizeof f, "%s/%c_%s.ppm", dir, k, nm);
	FILE *o = fopen(f, "wb"); if (!o) return;
	fprintf(o, "P6\n%d %d\n255\n", W, H);
	for (int i = 0; i < W * H; i++) { putc(p[i] >> 16, o); putc(p[i] >> 8, o); putc(p[i], o); }
	fclose(o);
}
static void pgm(const char *dir, char k, const char *nm, const uint8_t *p)
{
	char f[300]; snprintf(f, sizeof f, "%s/%c_%s.pgm", dir, k, nm);
	FILE *o = fopen(f, "wb"); if (!o) return;
	fprintf(o, "P5\n%d %d\n255\n", W, H);
	for (int i = 0; i < W * H; i++) putc(p[i / 8] >> (7 - (i & 7)) & 1 ? 255 : 0, o);
	fclose(o);
}

#define U24(p) ((p)[0] | (p)[1] << 8 | (p)[2] << 16)
int main(int argc, char **argv)
{
	const char *dir = 0; int timing = 0, opt = 0, every = 0;
	long wrongs = 0, unlogged = 0, recs = 0, wr = 0, rd = 0, outs = 0, ins = 0, d_in = 0, d_rd = 0, d_v = 0, frames = 0, badpix = 0, badframes = 0, badvram = 0, bad1 = 0, vbes = 0, drawn = 0, redraws = 0;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "-o")) dir = argv[++i];
		else if (!strcmp(argv[i], "-opt")) opt = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-every")) every = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-time")) timing = 1;
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f) { perror(argv[1]); return 1; }
	fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
	uint8_t *log = malloc(n + 16), *e = log + n, *p = log;
	if (fread(log, 1, n, f) != (size_t)n) return 1;
	snap_t t;
	VGAState *s = vga_init((char *)rv, sizeof rv, (uint8_t *)fb, W, H);
	if (*p++ != L_SNAP) { puts("not a log"); return 1; }
	memcpy(&t, p, sizeof t); p += sizeof t;
	uint8_t *vram0 = p; p += 0x40000;
	both_start(s, &t, vram0);
	uint8_t *body = p;
	v.opt = opt;

	if (timing) {
		for (int pass = 0; pass < 6; pass++) {
			both_start(s, &t, vram0);
			long ops = 0;
			double t0 = sec();
			for (p = body; p < e; ops++) {
				int k = *p++;
				if (pass & 1) switch (k) {
				case L_OUT: vnbvga_out(&v, 0x3b0 + p[0], p[1]); p += 2; break;
				case L_IN: vnbvga_in(&v, 0x3b0 + p[0]); p += 2; break;
				case L_W8: vnbvga_mem_write(&v, 0xa0000 + U24(p), p[3]); p += 4; break;
				case L_W16: vnbvga_mem_write16(&v, 0xa0000 + U24(p), p[3] | p[4] << 8); p += 5; break;
				case L_W32: { uint32_t x; memcpy(&x, p + 3, 4); vnbvga_mem_write32(&v, 0xa0000 + U24(p), x); p += 7; break; }
				case L_WS: { int len = p[3] | p[4] << 8; vnbvga_mem_write_run(&v, 0xa0000 + U24(p), p + 5, len); p += 5 + len; break; }
				case L_R8: vnbvga_mem_read(&v, 0xa0000 + U24(p)); p += 4; break;
				case L_VOUT: vnbvga_vbe_out(&v, 0x1ce + p[0], p[1] | p[2] << 8); p += 3; break;
				case L_VIN: p += 3; break;
				case L_FRAME: p += 26; break;
				case L_TICK: break;
				default: puts("bad log"); return 1;
				} else switch (k) {
				case L_OUT: vga_ioport_write(s, 0x3b0 + p[0], p[1]); p += 2; break;
				case L_IN: vga_ioport_read(s, 0x3b0 + p[0]); p += 2; break;
				case L_W8: vga_mem_write(s, U24(p), p[3]); p += 4; break;
				case L_W16: vga_mem_write16(s, U24(p), p[3] | p[4] << 8); p += 5; break;
				case L_W32: { uint32_t x; memcpy(&x, p + 3, 4); vga_mem_write32(s, U24(p), x); p += 7; break; }
				case L_WS: { int len = p[3] | p[4] << 8; vga_mem_write_string(s, U24(p), p + 5, len); p += 5 + len; break; }
				case L_R8: vga_mem_read(s, U24(p)); p += 4; break;
				case L_VOUT: vbe_write(s, p[0], p[1] | p[2] << 8); p += 3; break;
				case L_VIN: p += 3; break;
				case L_FRAME: p += 26; break;
				case L_TICK: break;
				}
			}
			double dt = sec() - t0;
			printf("%s: %ld records in %.3f s, %.1f million a second\n", pass & 1 ? "vnbvga   " : "reference", ops, dt, ops / dt / 1e6);
		}
		return 0;
	}

	while (p < e) {
		int k = *p++;
		recs++;
		if (every && recs % every == 0) { now += 5000; v.hold_cursor = v.hold_blink = -1; redraws += vnbvga_render_1bpp(&v, bits, W, H, 100); }
		switch (k) {
		case L_OUT: outs++; vga_ioport_write(s, 0x3b0 + p[0], p[1]); vnbvga_out(&v, 0x3b0 + p[0], p[1]); p += 2; break;
		case L_IN: {
			int port = 0x3b0 + p[0], a = vga_ioport_read(s, port) & 255, b = vnbvga_in(&v, port);
			ins++;
			if (port != 0x3da && port != 0x3ba) {
				if (a != p[1]) unlogged++;
				if (a != b && d_in++ < 10) printf("  port %x: reference %02x, ours %02x (index gr %x cr %x sr %x ar %x)\n", port, a, b, v.gr_index, v.cr_index, v.sr_index, v.ar_index);
			}
			p += 2; break;
		}
		case L_W8: wr++; vga_mem_write(s, U24(p), p[3]); vnbvga_mem_write(&v, 0xa0000 + U24(p), p[3]); p += 4; break;
		case L_W16: wr++; vga_mem_write16(s, U24(p), p[3] | p[4] << 8); vnbvga_mem_write16(&v, 0xa0000 + U24(p), p[3] | p[4] << 8); p += 5; break;
		case L_W32: { uint32_t x; wr++; memcpy(&x, p + 3, 4); vga_mem_write32(s, U24(p), x); vnbvga_mem_write32(&v, 0xa0000 + U24(p), x); p += 7; break; }
		case L_WS: { int len = p[3] | p[4] << 8; wr++; vga_mem_write_string(s, U24(p), p + 5, len); vnbvga_mem_write_run(&v, 0xa0000 + U24(p), p + 5, len); p += 5 + len; break; }
		case L_R8: {
			uint8_t a = vga_mem_read(s, U24(p)), b = vnbvga_mem_read(&v, 0xa0000 + U24(p));
			rd++;
			if (a != p[3]) unlogged++;
			if (a != b && d_rd++ < 5) printf("  memory %05x: reference %02x, ours %02x\n", U24(p) + 0xa0000, a, b);
			p += 4; break;
		}
		case L_VOUT: vbes++; vbe_write(s, p[0], p[1] | p[2] << 8); vnbvga_vbe_out(&v, 0x1ce + p[0], p[1] | p[2] << 8); p += 3; break;
		case L_VIN: {
			unsigned a = vbe_read(s, p[0]), b = vnbvga_vbe_in(&v, 0x1ce + p[0]);
			vbes++;
			if (a != b && d_v++ < 10) printf("  vbe %x[%x]: reference %04x, ours %04x\n", 0x1ce + p[0], v.vbe_index, a, b);
			p += 3; break;
		}
		case L_TICK: break;
		case L_FRAME: {
			int c = p[0], bl = p[1]; uint64_t h; char nm[17] = { 0 };
			memcpy(&h, p + 2, 8); memcpy(nm, p + 10, 16); p += 26;
			frames++;
			now += 20000;
			ref_frame(s, c, bl);
			if (hash64(fb, sizeof fb) != h) wrongs++;
			v.hold_cursor = c; v.hold_blink = bl;
			vnbvga_render_rgb(&v, mine, W, H, W * 4);
			long bad = 0; int fx = 0, fy = 0;
			for (int i = 0; i < W * H; i++) if ((fb[i] ^ mine[i]) & 0xffffff) { if (!bad++) { fx = i % W; fy = i / W; } }
			long bv = 0; int first = 0;
			for (int i = 0; i < 0x40000; i++) if (rv[i] != ((uint8_t *)vr)[i]) { if (!bv++) first = i; }
			for (int i = 0; i < 4; i++) drawn += vnbvga_render_1bpp(&v, bits, W, H, 100);	/* a screen that is off goes black at the fourth */
			v2 = v; v2.force = 1;
			vnbvga_render_1bpp(&v2, fresh, W, H, 100);
			int b1 = 0; for (int i = 0; i < H * 100; i++) b1 += bits[i] != fresh[i];
			if (bad || bv || b1) {
				if (badframes++ < 12) printf("  frame %s: %ld pixels differ (first %d,%d: %06x / %06x), %ld bytes of vram (first %05x), %d bytes of the kept 1-bit picture\n", nm, bad, fx, fy, fb[fy * W + fx], mine[fy * W + fx], bv, first, b1);
				badpix += bad; badvram += bv; bad1 += b1;
			}
			if (dir) { ppm(dir, 'r', nm, fb); pgm(dir, 'b', nm, bits); if (bad) ppm(dir, 'm', nm, mine); }
			break;
		}
		default: printf("bad log at %ld\n", (long)(p - log)); return 1;
		}
	}
	printf("%s: %ld records: %ld port writes, %ld port reads, %ld memory writes, %ld memory reads, %ld vbe\n", argv[1], recs, outs, ins, wr, rd, vbes);
	printf("  the log itself: %ld frames do not come out as recorded, %ld reads\n", wrongs, unlogged);
	printf("  ours against the reference: %ld frames, %ld with a difference; %ld pixels, %ld bytes of video memory; port reads %ld, memory reads %ld, vbe reads %ld\n", frames, badframes, badpix, badvram, d_in, d_rd, d_v);
	printf("  1-bit picture kept up to date (%ld changes drawn in between, %ld at frames) against drawn from nothing: %ld bytes differ\n", redraws, drawn, bad1);
	return badpix || badvram || bad1 || d_in || d_rd;
}
