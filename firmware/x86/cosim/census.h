/* census.h: counts what the guest runs; included by the patched i386.c with -DCOSIM_CENSUS (see mkref.py) */
#include <string.h>
/* [mode][opsz32][adsz32][map][opcode][reg field][memory form] */
static uint64_t census_n[4][2][2][2][256][8][2];
static uint64_t census_rep[4][3][256], census_repcx[4][3][256];   /* REP/REPNE string instructions, and their CX in all */
static uint64_t census_seg[8], census_irq[256], census_exc[256], census_int[4][256], census_total[4], census_lock;
static uint32_t census_first[2][256];                             /* CS:EIP linear of the first use */
static const u8 census_modrm1[32] = { /* one-byte opcodes with modrm, one bit each */
	0x0f,0x0f,0x0f,0x0f,0x0f,0x0f,0x0f,0x0f, 0,0,0,0, 0x0c,0x0a,0,0, 0xff,0xff,0,0, 0,0,0,0, 0xf3,0,0x0f,0xff, 0,0,0xc0,0xc0 };

static void cosim_census(CPUI386 *cpu, u8 b)
{
	int excno = cpu->excno; uword excerr = cpu->excerr, cr2 = cpu->cr2;
	int mode = !(cpu->cr0 & 1) ? 0 : (cpu->flags & VM) ? 3 : cpu->code16 ? 1 : 2;
	int op = !cpu->code16, ad = !cpu->code16, rep = 0, map = 0, reg = 0, mem = 0, k = 1;
#define CB() (cpu_load8(cpu, SEG_CS, cpu->ip + k, &b) ? (k++, 1) : 0)
	census_total[mode]++;
	for (;; ) {
		switch (b) {
		case 0x26: census_seg[SEG_ES]++; break;
		case 0x2e: census_seg[SEG_CS]++; break;
		case 0x36: census_seg[SEG_SS]++; break;
		case 0x3e: census_seg[SEG_DS]++; break;
		case 0x64: census_seg[SEG_FS]++; break;
		case 0x65: census_seg[SEG_GS]++; break;
		case 0x66: op = cpu->code16; break;
		case 0x67: ad = cpu->code16; break;
		case 0xf0: census_lock++; break;
		case 0xf2: rep = 2; break;
		case 0xf3: rep = 1; break;
		default: goto opcode;
		}
		if (!CB()) goto end;
	}
opcode:
	if (b == 0x0f) { map = 1; if (!CB()) goto end; }
	u8 opc = b;
	int has = map ? !((opc >= 0x05 && opc <= 0x0b) || (opc >= 0x30 && opc <= 0x37) || (opc >= 0x80 && opc <= 0x8f) ||
			  (opc >= 0xa0 && opc <= 0xa2) || (opc >= 0xa8 && opc <= 0xaa) || opc >= 0xc8)
		      : (census_modrm1[opc >> 3] >> (opc & 7)) & 1;
	if (has && CB()) {
		mem = b < 0xc0;
		if ((!map && ((opc & 0xfc) == 0x80 || (opc & 0xfe) == 0xc0 || (opc & 0xfc) == 0xd0 || (opc & 0xf6) == 0xf6 ||
			      (opc & 0xf8) == 0xd8 || opc == 0x8c || opc == 0x8e || opc == 0xfe || opc == 0xff)) ||
		    (map && (opc < 2 || opc == 0xba || (opc >= 0x20 && opc <= 0x26))))
			reg = (b >> 3) & 7;
	}
	if (!census_first[map][opc]) census_first[map][opc] = cpu->seg[SEG_CS].base + cpu->ip;
	census_n[mode][op][ad][map][opc][reg][mem]++;
	if (!map && opc == 0xcd && CB()) census_int[mode][b]++;
	if (rep && !map && ((opc >= 0xa4 && opc <= 0xa7) || (opc >= 0xaa && opc <= 0xaf) || (opc >= 0x6c && opc <= 0x6f))) {
		census_rep[mode][rep][opc]++;
		census_repcx[mode][rep][opc] += ad ? REGi(1) : REGi(1) & 0xffff;
	}
end:
	cpu->excno = excno; cpu->excerr = excerr; cpu->cr2 = cr2;
#undef CB
}

struct census_row { uint64_t n; int mode, op, ad, map, opc, reg, mem; };
static int census_cmp(const void *a, const void *b)
{
	const struct census_row *x = a, *y = b;
	return x->n < y->n ? 1 : x->n > y->n ? -1 : 0;
}
void cosim_census_report(FILE *f)
{
	static const char *mn[4] = { "real", "prot16", "prot32", "v86" };
	static struct census_row r[262144];
	int nr = 0;
	uint64_t all = 0, run = 0;
	for (int m = 0; m < 4; m++) all += census_total[m];
	fprintf(f, "instructions: %llu\n", (unsigned long long) all);
	for (int m = 0; m < 4; m++) fprintf(f, "  %-7s %12llu  %6.2f %%\n", mn[m], (unsigned long long) census_total[m], 100.0 * census_total[m] / (all ? all : 1));
	fprintf(f, "segment prefixes: ES %llu CS %llu SS %llu DS %llu FS %llu GS %llu; LOCK %llu\n", (unsigned long long) census_seg[0],
		(unsigned long long) census_seg[1], (unsigned long long) census_seg[2], (unsigned long long) census_seg[3],
		(unsigned long long) census_seg[4], (unsigned long long) census_seg[5], (unsigned long long) census_lock);
	fprintf(f, "\nstring instructions with REP: mode prefix opcode  times  sum of (E)CX at the start, mean (SCAS and CMPS stop earlier)\n");
	for (int m = 0; m < 4; m++) for (int p = 1; p < 3; p++) for (int o = 0; o < 256; o++) if (census_rep[m][p][o])
		fprintf(f, "  %-7s %-5s %02x %12llu %14llu %8.1f\n", mn[m], p == 1 ? "rep" : "repne", o, (unsigned long long) census_rep[m][p][o],
			(unsigned long long) census_repcx[m][p][o], (double) census_repcx[m][p][o] / census_rep[m][p][o]);
	fprintf(f, "\nexternal interrupts taken:"); for (int i = 0; i < 256; i++) if (census_irq[i]) fprintf(f, " %02x:%llu", i, (unsigned long long) census_irq[i]);
	fprintf(f, "\nexceptions:"); for (int i = 0; i < 256; i++) if (census_exc[i]) fprintf(f, " %02x:%llu", i, (unsigned long long) census_exc[i]);
	for (int m = 0; m < 4; m++) { fprintf(f, "\nINT n, %s:", mn[m]); for (int i = 0; i < 256; i++) if (census_int[m][i]) fprintf(f, " %02x:%llu", i, (unsigned long long) census_int[m][i]); }
	fprintf(f, "\n\nopcodes never run (one byte):");
	for (int o = 0; o < 256; o++) if (!census_first[0][o] && !strchr("\x26\x2e\x36\x3e\x64\x65\x66\x67\xf0\xf2\xf3\x0f", o ? o : 1)) fprintf(f, " %02x", o);
	fprintf(f, "\n0F opcodes run, with the linear address of the first use:");
	for (int o = 0; o < 256; o++) if (census_first[1][o]) fprintf(f, " %02x@%x", o, census_first[1][o]);
	fprintf(f, "\n\n%12s %7s %7s  mode    opsize addr  opcode  form\n", "count", "%", "sum %");
	for (int m = 0; m < 4; m++) for (int o = 0; o < 2; o++) for (int a = 0; a < 2; a++) for (int p = 0; p < 2; p++)
	for (int c = 0; c < 256; c++) for (int g = 0; g < 8; g++) for (int e = 0; e < 2; e++) {
		uint64_t n = census_n[m][o][a][p][c][g][e];
		if (n && nr < 262144) r[nr++] = (struct census_row) { n, m, o, a, p, c, g, e };
	}
	qsort(r, nr, sizeof r[0], census_cmp);
	for (int i = 0; i < nr; i++) {
		run += r[i].n;
		fprintf(f, "%12llu %7.3f %7.2f  %-7s o%d    a%d    %s%02x", (unsigned long long) r[i].n, 100.0 * r[i].n / all, 100.0 * run / all, mn[r[i].mode],
			r[i].op ? 32 : 16, r[i].ad ? 32 : 16, r[i].map ? "0f " : "", r[i].opc);
		fprintf(f, r[i].reg ? " /%d" : "", r[i].reg);
		fprintf(f, "%s\n", r[i].mem ? "  mem" : "");
	}
}
