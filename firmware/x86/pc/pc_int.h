/* pc_int.h : between the files of the machine; not for front-ends */
#ifndef VNB_PC_INT_H
#define VNB_PC_INT_H
#include <string.h>
#include "i386.h"
#include "vnbpc.h"

#ifndef PC_LOG_ENTRIES
#define PC_LOG_ENTRIES 96		/* 0 = no log */
#endif

typedef struct { u8 irr, isr, imr, base, prio, icw, need4, readisr, autoeoi, special, poll, line; } pic_t;
typedef uint64_t u64;
typedef struct { u64 start; u32 n; u8 mode, rw, wlow, wsecond, rsecond, latched, status_latched, status, gate, armed, bcd; u16 latch; u32 held; } pit_ch;

typedef struct {
	CPUI386 *cpu;
	pc_config cfg;
	pic_t pic[2];
	u8 pic_out;			/* an interrupt is waiting for the CPU */
	u8 reset_req, port92, port61, cmos_idx, post_code;
	pit_ch pit[3];
	u64 irq0_at;			/* PIT clock of the next IRQ 0 */
	u64 irq0_last;			/* and when the last one was flagged */
	u8 irq0_on;
	u8 cmos[128];
	u32 rtc_base;			/* seconds since 1980 at now_us == 0 */
	u64 rtc_next; u8 rtc_c;
	u16 dma[2][8]; u8 dma_ff[2], dma_page[16], dma_reg[2][8];
	pc_counters n;
} machine;
extern machine M;

/* machine.c */
void pic_raise(int irq);		/* a rising edge on the line */
void pic_lower(int irq);		/* the line falls before it was taken */
void pic_bios_setup(void);
void pic_unmask(int irq);
void pc_catch_up(void);		/* flags a timer tick that has come due, after a long host call */
void io_bios_timer(void);		/* channel 0: mode 3, 65536; channel 2: mode 3 */
void pc_log(int kind, int key, int val);	/* 'r','w' ports, 'b' BIOS function (key = int << 8 | ah), 'k' keyboard controller, 'm' mouse */
u32 rtc_seconds(void);
void rtc_set_seconds(u32 s);
void secs_to_date(u32 s, int *y, int *mo, int *d, int *h, int *mi, int *se, int *wd);
u32 date_to_secs(int y, int mo, int d, int h, int mi, int se);
static inline u64 now_us(void) { return M.cfg.now_us(); }

/* kbc.c */
void kbc_reset(void);
u8 kbc_read(int port);
void kbc_write(int port, u8 v);
void kbc_poll(void);
int kbc_waiting(void);
void kbc_leds(int l);
void kbc_bios_enable(void);		/* what POST leaves: interrupts and translation on */
void mouse_bios(int on);		/* INT 15h C200h */
void mouse_reset(void);
void mouse_set(int what, int val);	/* 0 rate, 1 resolution, 2 scaling */
int mouse_status(int i);

/* bios.c */
void bios_install(void);		/* ROM into memory */
void bios_out(int port);
#endif
