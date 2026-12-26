/* sndwav.h : for pcbench: what the PC plays, as a WAV file (16 bits, mono, 22200 Hz), silence between the sounds kept.
 * Command `wav <file>': begins; `wav -': ends and says how much, the last DSP commands and so on. */
#include "snd.h"
#define WAV_HZ 22200u
#if PC_ADLIB
#include "sndwav_fm.h"
#endif
#if !PC_ADLIB
static int16_t wav_ring[1 << 14];
static FILE *wav_f;
static uint64_t wav_t0, wav_n;
#endif
static void wav_init(void) { snd_ring.buf = wav_ring; snd_ring.mask = (sizeof wav_ring / 2) - 1; snd_ring.millihz = WAV_HZ * 1000;
#if PC_ADLIB
	fm_init();
#endif
}
static void wav_drain(uint64_t us)
{
#if PC_ADLIB
	fm_drain(us); return;
#endif
	uint32_t w = snd_ring.w, r = snd_ring.r;
	static const int16_t zero;
	if (wav_f && r == w && !snd_ring.open)
		for (uint64_t want = (us - wav_t0) * WAV_HZ / 1000000; wav_n < want; wav_n++) fwrite(&zero, 2, 1, wav_f);
	for (; r != w; r++) if (wav_f) { fwrite(&wav_ring[r & snd_ring.mask], 2, 1, wav_f); wav_n++; }
	snd_ring.r = r;
}
static void wav_cmd(const char *arg, uint64_t us, char *out)
{
	wav_drain(us);
	if (wav_f) {
		uint32_t b = wav_n * 2, h[11] = { 0x46464952, 36 + b, 0x45564157, 0x20746d66, 16, 0x00010001, WAV_HZ, WAV_HZ * 2, 0x00100002, 0x61746164, b };
		rewind(wav_f); fwrite(h, 4, 11, wav_f); fclose(wav_f); wav_f = NULL;
	}
	if (*arg && *arg != '-' && (wav_f = fopen(arg, "wb"))) { uint32_t h[11] = { 0 }; fwrite(h, 4, 11, wav_f); wav_t0 = us; wav_n = 0; }
	const struct snd_stat *k = &snd_stat;
	int m = sprintf(out, "ok %.3f s; since the start: samples %u, lost %u, starts %u, speaker on %u, peak %d; SB resets %u, commands %u, blocks %u, bytes %u, irqs %u, stalls %u, unknown %06x, %u us a byte; last:",
		wav_n / (double)WAV_HZ, k->made, k->full, k->starts, k->spk, k->peak, k->sb_reset, k->sb_cmds, k->sb_blocks, k->sb_bytes, k->sb_irqs, k->sb_stall, k->sb_unknown, k->sb_period);
	for (uint32_t i = k->sb_cmds > 16 ? k->sb_cmds - 16 : 0; i < k->sb_cmds; i++) m += sprintf(out + m, " %02x", k->cmd[i & 15]);
#if PC_ADLIB
	m += fm_show(out + m);
#endif
	strcpy(out + m, "\n");
}
