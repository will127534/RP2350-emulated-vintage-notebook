/* greycost.c: M33 instructions for a grey picture; built and run by greycost.sh. Arguments: VGA states of pcbench (VNB_STATE) */
#include "../../cpu/bare.h"
#define spread4 spread4_vga
#include "../vnbvga.c"
#undef spread4
#include "../vnbrender.c"
uint32_t vnbgrey_work[VNBGREY_WORK / 4];
static vnbvga_t v; static uint32_t vr[65536], a[15000], b[15000];
static uint8_t frame[60000];
static uint64_t grey(int all) { uint64_t p[2], q[2]; counters(p); vnbgrey_render(&v, (uint8_t *)a, (uint8_t *)b, 0, all); counters(q); return q[1] - p[1]; }
static uint64_t bw(int force) { uint64_t p[2], q[2]; v.force = force; counters(p); vnbvga_render_1bpp(&v, frame, 800, 600, 100); counters(q); return q[1] - p[1]; }
int main(int c, char **arg)
{
	counters_start();
	for (int k = 1; k < c; k++) {
		const uint8_t *f = map_file(arg[k]);
		vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
		memcpy(v.sr, f, 8 + 16 + 0x19 + 0x15); f += 8 + 16 + 0x19 + 0x15;
		v.ar_index = *f++; v.dac_mask = *f++; memcpy(v.dac, f, 768); f += 768; memcpy(v.vbe, f, 22); f += 22; memcpy(&v.vbe_start, f, 4); f += 4; memcpy(vr, f, sizeof vr);
		v.opt = VNB_BLACK_IS_1 | VNB_ENLARGE; v.pal_touched = 1;
		vnbgrey.gain_set = 20;
		grey(1); uint32_t all = grey(1), none = grey(0);
		v.pal_touched = 1; uint32_t samepal = grey(0);
		for (int i = 0; i < 768; i++) v.dac[i] ^= 1;
		v.pal_touched = 1; uint32_t pal = grey(0);
		v.dirty[(v.cr[12] << 8 | v.cr[13]) >> 6] = 1; uint32_t few = grey(0);
		uint64_t p[2], q[2]; counters(p); vnbgrey_wants(&v); counters(q);
		bw(1); uint32_t old = bw(1);
		printf("%-22s %4ux%-4u whole %8u; nothing changed %6u; palette written, the same %6u, another %8u; 64 addresses changed %7u; wants() %4u; the 1-bit picture %8u\n",
			strrchr(arg[k], '/') + 1, vnbgrey.w, vnbgrey.h, all, none, samepal, pal, few, (uint32_t)(q[1] - p[1]), old);
	}
	return 0;
}
