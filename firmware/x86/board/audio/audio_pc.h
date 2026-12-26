/* audio_pc.h : the notebook's codec, speakers and headphone jack for the PC (SOUND=1). The hardware part is the Mac firmware's, line for line
 * (codec_mac.inc); ours is only the way from the PC's sample ring (../../pc/snd.h) to the I2S buffers. All on core 0. */
#ifndef AUDIO_PC_H
#define AUDIO_PC_H
#include <stdint.h>
void audio_start(void);		/* after input_start(), before the panel and the machine's core: about 20 ms, uses I2C0 */
void audio_poll(void);		/* the main loop: plug and overcurrent watch, four times a second */

/* for the probe (pc.py ... sound) */
struct audio_pc_stat {
	uint32_t ready;		/* 1: codec answered and set up, I2S running */
	uint32_t stage;		/* how far the set-up came (audio_debug_stage), | page << 8 | register << 16 of the last I2C fault */
	uint32_t irqs;		/* I2S buffers sent, 256 samples each */
	uint32_t played;	/* samples taken from the ring */
	uint32_t under;		/* the ring ran dry in the middle of a sound */
	uint32_t sounds;	/* times a sound began */
	uint32_t low;		/* least samples in the ring while a sound was on (since the last under-run or start) */
	uint32_t peak;		/* highest sample sent */
	uint32_t millihz;	/* the true sample rate */
	uint32_t left_off;	/* 1: the speaker stage is given up until the next start (codec_speaker_watch) */
	uint32_t resets;	/* power-stage resets in the present row */
};
extern struct audio_pc_stat audio_pc_stat;
#endif
