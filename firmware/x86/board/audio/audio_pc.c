/* audio_pc.c: see audio_pc.h */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "hw.h"
#include "i2s_audio.pio.h"
#include "snd.h"
#include "audio_pc.h"
#if ADLIB
#include "adlib.h"
#endif

static inline void audio_debug_raw(const char *m) { (void)m; }
static void audio_fill_dma_buffer(uint index);
#pragma GCC diagnostic ignored "-Wunused-variable"		/* the Mac's sound state comes along with the rest */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "codec_mac.inc"

struct audio_pc_stat audio_pc_stat;
#define A audio_pc_stat
#define RING 2048u		/* samples, 92 ms */
#define CUSHION 925u		/* as the Mac firmware: 42 ms are in the ring before a sound begins, for the times the machine's core is late */
static int16_t ring[RING] __attribute__((aligned(4)));

#if ADLIB
/* The AdLib's chip runs here, for the 11.5 ms of the PC's time that have just gone by, and is added to the buffer. No cushion is needed: what the
 * PC wrote up to now is in the queue. */
static void fm_add(uint32_t *d)
{
	static uint32_t t, frac;	/* the PC's time of the next sample, us */
	static int32_t b[64];
	uint32_t us = time_us_32(), now = adlib_now(), per = AUDIO_DMA_FRAMES * 1000000000ull / A.millihz;
	int32_t off = now - per - 500 - t;
	if (off > 4000 || off < -4000) t = now - per - 500;	/* the start, or the PC began anew */
	for (int j = 0; j < AUDIO_DMA_FRAMES; j += 64) {
		memset(b, 0, sizeof b);
		if (!adlib_mix(b, 64, t + per * j / AUDIO_DMA_FRAMES)) continue;
		for (int i = 0; i < 64; i++) {
			int32_t s = ((int32_t)d[2 * (j + i)] >> 16) + b[i];
			s = s > 28000 ? 28000 : s < -28000 ? -28000 : s;	/* the loudest these speakers were tried with */
			d[2 * (j + i)] = d[2 * (j + i) + 1] = audio_sample_to_slot(s);
		}
	}
	frac += AUDIO_DMA_FRAMES * 1000000000ull % A.millihz;
	t += per;
	if (frac >= A.millihz) { frac -= A.millihz; t++; }
	if ((us = time_us_32() - us) > adlib_stat.us) adlib_stat.us = us;
}
#endif

/* 256 samples from the ring; what is not there is silence */
static void audio_fill_dma_buffer(uint index)
{
	static bool on;
	uint32_t *d = audio_dma_buf[index], r = snd_ring.r, open = snd_ring.open;
	__dmb();						/* `open' first: what comes in after it only makes more */
	uint32_t n = snd_ring.w - r, i = 0;
	if (audio_dbg_tone) {					/* 440 Hz, a quarter of full scale, as in the Mac firmware */
		static uint32_t phase;
		for (; i < AUDIO_DMA_FRAMES; i++, phase = phase == 49 ? 0 : phase + 1) d[2 * i] = d[2 * i + 1] = audio_sample_to_slot(phase < 25 ? 8000 : -8000);
		return;
	}
	if (!on && (n >= CUSHION || (n && !open))) { on = true; A.sounds++; A.low = RING; }
	if (on) {
		if (open && n < A.low) A.low = n;
		uint32_t k = n < AUDIO_DMA_FRAMES ? n : AUDIO_DMA_FRAMES;
		for (; i < k; i++) {
			int32_t s = ring[(r + i) & (RING - 1)];
			if (s > (int32_t)A.peak) A.peak = s;
			d[2 * i] = d[2 * i + 1] = audio_sample_to_slot(s);
		}
		__dmb();
		snd_ring.r = r + k; A.played += k;
		if (k < AUDIO_DMA_FRAMES) { on = false; if (open) A.under++; }
	}
	for (; i < AUDIO_DMA_FRAMES; i++) d[2 * i] = d[2 * i + 1] = 0;
#if ADLIB
	fm_add(d);
#endif
}

void audio_start(void)			/* the Mac firmware's audio_init() without its start tones */
{
	audio_debug_stage = 1;
	audio_hw_init();
	audio_i2s_init();
	audio_dma_init();
	A.millihz = snd_ring.millihz = audio_i2s_actual_millihz;
#if ADLIB
	adlib_init(A.millihz);
	irq_set_priority(DMA_IRQ_1, PICO_LOWEST_IRQ_PRIORITY);	/* up to 1 ms a buffer now: the ESP32's UART and USB go first */
#endif
	audio_debug_stage = 2;
	audio_codec_release();
	audio_debug_stage = 3;
	if (codec_probe()) codec_ready = codec_init();
	if (codec_ready) {
		audio_debug_stage = 16;
		snd_ring.buf = ring; snd_ring.mask = RING - 1;		/* without a codec the PC's samples go nowhere */
		audio_ready = true;
		audio_ready_at = get_absolute_time();
		dma_channel_set_read_addr(audio_dma_chan, audio_dma_buf[0], true);
		audio_dma_started = true;
		audio_debug_stage = 19;
	}
	A.ready = codec_ready;
	A.stage = audio_debug_stage | codec_error_page << 8 | codec_error_reg << 16;
}

void audio_poll(void)			/* the Mac firmware's audio_task(), as far as it is not about the Mac's sound */
{
	absolute_time_t now = get_absolute_time();
	uint32_t s = save_and_disable_interrupts();	/* it has stopped, and no interrupt is coming that would start it again */
	if (audio_dma_started && !dma_channel_is_busy(audio_dma_chan) && !(dma_hw->intr & (1u << audio_dma_chan)))
		dma_channel_set_read_addr(audio_dma_chan, audio_dma_buf[audio_dma_active_buf], true);
	restore_interrupts(s);
	if (audio_ready) {
		codec_plug_watch(now);
		if (!spk_off_for_plug)		/* speakers switched off for a plug are not "recovered" */
			codec_speaker_watch(now);
	}
	A.irqs = audio_dma_irq_count; A.left_off = spk_left_off; A.resets = spk_stage_resets;
}
