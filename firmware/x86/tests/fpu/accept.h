/* accept.h: differences from the PC's processor that are meant. accept_diff(): 0 = none of them, else the class + 1.
 * All of them in the transcendental functions only (F2XM1 FYL2X FPTAN FPATAN FYL2XP1 FSINCOS FSIN FCOS).
 *   C1 or P   results equal, only C1 ("rounded up") differs: the PC's processor does not always tell the truth there; or it calls an
 *             exact FYL2X (x a power of two) inexact
 *   last bit  the result differs by one unit of the last place (truth.py says which one is nearer to the true value)
 *   domain    an operand for which the instruction is not defined: F2XM1 beyond +-1, FYL2XP1 outside -(1 - sqrt(1/2)) .. sqrt(2) - 1 */
enum { NACC = 3 };
static const char *accn[NACC] = { "C1 or P only", "last bit", "outside the domain" };
static double ulps(const uint16_t *a, const uint16_t *b)	/* two registers, as ordered integers */
{
	uint64_t x, y; memcpy(&x, a, 8); memcpy(&y, b, 8);
	if ((a[4] ^ b[4]) >> 15) return 1e30;
	int ea = a[4] & 0x7fff, eb = b[4] & 0x7fff, e = (ea ? ea : 1) - (eb ? eb : 1);
	if (e == 0) return x > y ? x - y : y - x;
	if (e == 1) return (double)(x - (1ull << 63)) * 2 + (double)(~0ull - y) + 1;
	if (e == -1) return (double)(y - (1ull << 63)) * 2 + (double)(~0ull - x) + 1;
	return 1e30;
}
static int accept_diff(const Vec *v, const uint16_t *in, const uint16_t *want, const uint16_t *got, Stat *t)
{
	u32 op = v->op; double d = 0, x;
	uint16_t a[NW], b[NW];
	if (v->nins != 1 || (op >> 8) != 1 || !(op == 0x1f0 || op == 0x1f1 || op == 0x1f2 || op == 0x1f3 || op == 0x1f9 || op == 0x1fb || op >= 0x1fe)) return 0;
	const uint16_t *r = in + 14; uint64_t m; memcpy(&m, r, 8); u32 e = r[4] & 0x7fff;
	if (op == 0x1f0 && e >= 0x3fff && e < 0x7fff) return 3;
	if (op == 0x1f9 && e < 0x7fff && (r[4] >> 15 ? e > 0x3ffd || (e == 0x3ffd && m > 0x95f619980c4336f7ull) : e > 0x3ffd || (e == 0x3ffd && m > 0xd413cccfe7799211ull))) return 3;
	memcpy(a, want, sizeof a); memcpy(b, got, sizeof b);
	a[2] &= ~0x200; b[2] &= ~0x200;
	if (op == 0x1f1 && (a[2] & 0x20) && !(b[2] & 0x20) && !(m & (m - 1))) { b[2] |= 0x20; if (!(in[0] & 0x20)) b[2] |= 0x8080; }
	if ((got[18] & 0x7fff) <= 1) { a[2] &= ~0x8090; b[2] &= ~0x8090; }	/* the same question at the denormal numbers: was it exact, was it tiny */
	if (!memcmp(a, b, sizeof a)) return 1;
	for (int i = 0; i < 2; i++) { x = ulps(a + 14 + 5 * i, b + 14 + 5 * i); if (x > d) d = x; memcpy(b + 14 + 5 * i, a + 14 + 5 * i, 10); }
	a[4] = b[4] = 0;	/* a tag can change with the last bit */
	if (memcmp(a, b, sizeof a)) return 0;
	if (d > t->worst) t->worst = d;
	return d <= 1 ? 2 : 0;
}
