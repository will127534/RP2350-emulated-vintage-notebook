/* jobs.h: runs by itself after a flash. Module numbers: the order in build.py. Checkpoint n = n * 10 million instructions; the
 * recordings type WIN at 60 million, 29 = the end (289.9 million). */
#define R(m, rec, a, b) { J_REC, m, rec, a, b }
#define VARIANTS(rec) R(6, rec, 6, 10), R(7, rec, 6, 10), R(8, rec, 6, 10), R(9, rec, 6, 10), R(0, rec, 6, 10), R(1, rec, 6, 10), \
	R(2, rec, 6, 10), R(3, rec, 6, 10), R(4, rec, 6, 10), R(5, rec, 6, 10)
static const Job first_jobs[] = {
	R(6, 0, 0, 1),
	VARIANTS(0), VARIANTS(1),
	R(6, 1, 0, 29), R(6, 0, 0, 29),
	{ J_SYNTH, 6, .stride = 0x106 }, { J_SYNTH, 6, .stride = 0x106, .flags = F_GUEST_RAM },
	{ J_SYNTH, 6, .stride = 2 }, { J_SYNTH, 6, .stride = 2, .flags = F_GUEST_RAM },
};
