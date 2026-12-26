/* snd.h : the PC's sound: the speaker (timer channel 2, port 61h) and a Sound Blaster (DSP 2.00, 8 bits mono, port 220h, IRQ 5, DMA 1).
 * Built in with -DPC_SOUND=1. The machine makes the finished samples itself, up to its own time, and puts them into a ring; whoever plays
 * them takes them out. Nothing here waits for the player: a full ring loses samples, a missing one (buf NULL) loses all, the
 * interrupts and the DMA counters go on the same. */
#ifndef PC_SND_H
#define PC_SND_H
#include <stdint.h>

#define SB_PORT 0x220
#ifndef SB_IRQ
#define SB_IRQ 5		/* not 7: a request read away from the 8259 shows up as a false IRQ 7 */
#endif
#define SB_DSP 0x200		/* the version the Windows driver for the 1.5 asks for at least */

/* One writer (the machine's core) and one reader. Set buf, mask and millihz before pc_init. */
struct snd_ring {
	int16_t *buf;
	uint32_t mask;			/* samples - 1, samples a power of two */
	uint32_t millihz;		/* the player's true rate, by the clock now_us comes from: then the two never drift apart */
	volatile uint32_t w, r;		/* samples put in, taken out */
	volatile uint32_t open;		/* 1: a sound is on and more will come; 0: what is in the ring is the end of it */
};
extern struct snd_ring snd_ring;

/* For status lines. */
struct snd_stat {
	uint32_t made, full;		/* samples made; lost because the ring was full */
	uint32_t starts;		/* times the output went from silent to on */
	uint32_t spk;			/* the speaker's data bit went up */
	uint32_t sb_reset, sb_cmds, sb_blocks, sb_bytes, sb_irqs;	/* bytes = played through DMA */
	uint32_t sb_stall;		/* a sample was due and DMA channel 1 closed */
	uint32_t sb_unknown;		/* commands not known, the last one in bits 31-24 */
	uint32_t sb_period;		/* us a byte */
	uint8_t cmd[16];		/* the last DSP commands, a ring; n = sb_cmds */
	int32_t peak;			/* highest sample so far */
};
extern struct snd_stat snd_stat;

/* what machine.c calls */
extern uint8_t snd_busy;		/* snd_poll wanted */
extern uint8_t snd_spk_on;		/* the speaker's data bit */
void snd_reset(void);
void snd_poll(void);
void snd_sync(void);			/* before the timer's channel 2 is changed */
void snd_port61(uint8_t v);		/* before port 61h is changed */
void snd_dma(int r, uint8_t v);		/* controller 1's register r was written */
void snd_dma_look(int r);		/* it is about to be read */
uint8_t snd_dma_status(void);
uint8_t sb_read(int port);
void sb_write(int port, uint8_t v);
#endif
