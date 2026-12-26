/* vnbpc.h : vnb386's PC around a 386 CPU (x86/include/i386.h): what a front-end calls.
 * One machine per program; all state is static, nothing is allocated after pc_init
 * (and there only by the CPU itself). */
#ifndef VNBPC_H
#define VNBPC_H
#include <stdint.h>
#include "video_if.h"

/* The private ports of the BIOS calls, one for each service. Below 100h, so that the ROM can use the two-byte
 * OUT imm8,AL and no register is touched. A write only counts when it comes from our ROM. */
#define PC_BIOS_PORTS 12
#ifndef PC_BIOS_PORT
#define PC_BIOS_PORT 0xB4
#endif

enum { PC_FD0 = 0, PC_FD1 = 1, PC_HD0 = 2, PC_HD1 = 3, PC_DISKS = 4 };

typedef struct {
	uint8_t *mem;			/* guest memory, from address 0; the first 1 MB must be there */
	uint32_t mem_size;
	const uint8_t *vga_rom;		/* VGA BIOS image, or NULL: then our own small INT 10h */
	uint32_t vga_rom_size;
	const uint8_t *font16;		/* 256 x 16 bytes, only used with our own INT 10h; may be NULL */
	video_if video;
	int cpu_gen;			/* 3 */
	uint64_t (*now_us)(void);	/* the one clock of the machine; must never go back */
	uint32_t rtc_secs;		/* local time at now_us() == 0, seconds since 1 Jan 1980 */
	/* n sectors of 512 bytes; 0 = good. buf is guest memory itself in the usual case */
	int (*disk_io)(int unit, uint32_t lba, uint32_t n, uint8_t *buf, int write);
	uint32_t disk_sectors[PC_DISKS];	/* 0 = no such drive */
	uint8_t disk_readonly[PC_DISKS];
	int fpu;			/* 1: there is an 80387, if the CPU core has one built in (VNB386_FPU) */
	uint32_t (*disk_size)(int unit, uint32_t sectors);	/* may be NULL. Asked for each hard disk at every start of the PC (Ctrl-Alt-Del too): its sectors now */
	int boot_hd_first;		/* 1: the hard disk is tried before the floppy */
	int post_screen;		/* the start-up screen before the first disk is read: 0 none, 1 at once, 2 with the memory count running (bios.c) */
} pc_config;

typedef struct {
	uint32_t bios_calls, bios_retries, bios_by_service[PC_BIOS_PORTS];
	uint32_t port_reads, port_writes;
	uint32_t irqs;
	uint32_t disk_reads, disk_writes, sectors_read, sectors_written;
} pc_counters;

void pc_init(const pc_config *cfg);
/* Runs one slice (at most `steps` instructions). Returns 0, or, when the CPU sits in HLT, the number of microseconds
 * until the next thing the machine itself has to do: the front-end may sleep that long or move its clock on. */
uint32_t pc_run(int steps);
void pc_reset(void);
long pc_cycles(void);
void pc_key(int scancode, int down);	/* set 1; 0x1xx or 0xE0xx = extended; 0xE1 = Pause */
void pc_mouse(int dx, int dy, int buttons);	/* dy positive = down; buttons 1 left, 2 right, 4 middle */
int pc_leds(void);			/* the keyboard's lamps as the PC wants them: 1 Scroll Lock, 2 Num Lock, 4 Caps Lock */
/* for a front-end with a queue: 1 = the last keys are through, give the next */
int pc_key_room(void);
/* 1 = the last movement and button have been read by the guest, give the next; 0 = not yet; -1 = the guest does not listen to its mouse */
int pc_mouse_ready(void);
void pc_disk_changed(int unit, uint32_t sectors);	/* another floppy (0 = taken out) */
const pc_counters *pc_get_counters(void);
struct CPUI386 *pc_cpu(void);
uint32_t pc_state_bytes(void);
extern struct pc_fpu { uint32_t on, errors; const uint32_t *ops; } pc_fpu_stat;	/* the coprocessor: there, IRQ 13 raised, instructions so far (NULL without one) */

/* log of everything asked for that is not implemented. pc_log_get(i) returns 0 when there are no more. */
typedef struct { uint8_t kind; uint16_t key; uint16_t val; uint16_t cs; uint32_t ip; uint32_t count; } pc_log_entry;
int pc_log_get(int i, pc_log_entry *e);
#endif
