/* sndwav_fm.h : wav_drain of sndwav.h with the AdLib's chip mixed in, for builds with -DPC_ADLIB=1. The chip is asked in the same order as on the
 * board: after the machine has run, for the time gone by. FM_TRACE=<file> in the environment: every register write, {us, register << 8 | value},
 * two 32-bit words each, for opltest/. */
#include "adlib.h"
static int16_t wav_ring[1 << 14];
static FILE *wav_f, *fm_f;
static uint64_t wav_t0, wav_n;
static uint32_t fm_seen, fm_clipped;
static void fm_init(void) { adlib_init(WAV_HZ * 1000); if (getenv("FM_TRACE")) fm_f = fopen(getenv("FM_TRACE"), "wb"); }
static void fm_put(uint32_t r, int n)		/* n samples from the ring's place r on; r = -1: silence */
{
	int32_t b[256];
	for (int i = 0; i < n; i++) b[i] = r == (uint32_t)-1 ? 0 : wav_ring[(r + i) & snd_ring.mask];
	adlib_mix(b, n, (uint32_t)(wav_t0 + wav_n * 1000000 / WAV_HZ));
	for (int i = 0; i < n; i++) {
		int16_t s = b[i] > 28000 ? 28000 : b[i] < -28000 ? -28000 : b[i];
		if (s != b[i]) fm_clipped++;
		if (wav_f) fwrite(&s, 2, 1, wav_f);
	}
	wav_n += n;
}
static void fm_drain(uint64_t us)
{
	for (; fm_seen != adlib_q.w; fm_seen++) {
		uint32_t e = adlib_q.e[fm_seen % ADLIB_QUEUE], x[2] = { (uint32_t)us - ((uint32_t)(us >> 5) - (e >> 16) & 0xffff) * 32, e & 0xffff };
		if (fm_f) { fwrite(x, 4, 2, fm_f); fflush(fm_f); }
	}
	uint32_t w = snd_ring.w, r = snd_ring.r;
	if (r == w && !snd_ring.open) {
		uint64_t want = (us - wav_t0) * WAV_HZ / 1000000;
		while (wav_n < want) fm_put(-1, want - wav_n > 256 ? 256 : want - wav_n);
	}
	while (r != w) { uint32_t n = w - r > 256 ? 256 : w - r; fm_put(r, n); r += n; }
	snd_ring.r = r;
}
static int fm_show(char *out)
{
	const struct adlib_stat *a = &adlib_stat;
	return sprintf(out, "; FM: writes %u, queue full %u times, at most %u waiting, status read %u (timer through %u), notes %u, samples %u, channels at most %u, peak %d; clipped %u",
		a->writes, a->over, a->depth, a->status, a->detect, a->keys, a->samples, a->most, a->peak, fm_clipped);
}
