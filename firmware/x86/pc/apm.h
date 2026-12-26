/* apm.h: APM BIOS 1.1 of vnb386's PC (INT 15h AH=53h, 16- and 32-bit protected-mode entry): battery for the guest, and rest while the guest is idle.
 * Only in builds with -DPC_APM=1. The code is in apm_bios.h (part of bios.c). */
#ifndef VNB_APM_H
#define VNB_APM_H
#include <stdint.h>
/* The front-end says how the battery is, from any core, as often as it likes. percent 0-100, -1 = not known (or no battery);
 * mains 1 plugged in, 0 on battery, -1 not known; charging 1 = yes; minutes left, -1 = not known. Until the first call nothing is known. */
void pc_power(int percent, int mains, int charging, int minutes);
#ifndef PC_APM_LOW
#define PC_APM_LOW 10		/* percent: on battery at or below it, the guest gets the event "battery low", once */
#endif
typedef struct {
	uint32_t calls[16];	/* 5300h .. 530Fh, from anywhere */
	uint32_t pm_calls;	/* of them through the protected-mode entry */
	uint32_t errors, last_error;	/* answered with carry (without 80h, no event): AL of the call << 8 | code */
	uint32_t connect;	/* now: 0 none, 1 real mode, 2 16-bit, 3 32-bit protected mode */
	uint32_t version;	/* 1.0 until the guest's driver has asked for 1.1 (530Eh) */
	uint32_t rests;		/* CPU-idle calls that rested */
	uint32_t skips;		/* CPU-idle calls that returned at once, because an interrupt had come since the last one */
	uint32_t halts;		/* times pc_run said the machine is at rest, for a HLT or an idle call */
	uint32_t naps;		/* rests because a DOS program did nothing but ask for a key (INT 16h) */
	uint32_t rest_ms, rest_us;	/* together: how long the machine was at rest */
	uint32_t since_ms;	/* the machine's clock when the PC was last started: the counters run from there */
	uint32_t power;		/* what pc_power() was told last: percent | mains << 8 | charging << 10 | minutes << 16; FFh, 3, FFFFh = not known */
	uint32_t events;	/* events handed over */
} pc_apm_stat_t;
extern pc_apm_stat_t pc_apm_stat;
/* A DOS program must have done nothing but ask for a key for this long before the CPU is paused; ~0 = never. Any key, mouse, disk or port access starts it again */
extern volatile uint32_t pc_apm_nap_after_ms;	/* 3000 */

/* machine.c only */
void apm_reset(void);
void apm_port(void);
#define PC_APM_PORT 0xB2	/* the port of the protected-mode entry; an AT has nothing there, and real APM BIOSes use it for the same */
extern uint8_t apm_pausing;	/* apm_resting() is worth asking */
int apm_resting(void);		/* 1: the CPU need not run before the next interrupt, or before apm_nap_left() */
uint32_t apm_nap_left(void);	/* us */
extern uint32_t apm_free_ports;	/* accesses of port 92h: DOS looks at the A20 line in its waiting loop */
extern uint32_t apm_other_irqs;	/* interrupts taken, without the timer's */
extern uint8_t apm_at_rest;
void apm_rest_begin(void);
void apm_rest_end(void);
#endif
