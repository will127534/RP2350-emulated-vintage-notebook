/* pcdisk.h: the PC's drive C: as the file PC/WIN31.HDD on the SD card. All of it runs on the machine's core.
 * FatFs only finds the file, or makes it once: PC (folder) and WIN31.HDD at its full length. From then on the disk is read and written straight in
 * the file's own sectors, so no folder, FAT or any other file on the card is written again. Every write is on the card when the
 * PC's disk call returns; there is nothing to flush. */
#ifndef PCDISK_H
#define PCDISK_H
#include <stdint.h>
#include <stdbool.h>

enum { PD_NONE, PD_FOUND, PD_CREATED,		/* 1, 2: the PC runs from the card */
	PD_OFF = 10, PD_NO_CARD, PD_NO_MOUNT, PD_FULL, PD_NOT_A_DISK, PD_NOT_ALLOWED, PD_IO, PD_POWER, PD_NO_SOURCE, PD_CUT };	/* why it does not */
typedef struct {
	volatile uint32_t magic, state;
	uint32_t fresult, stage;		/* the last FatFs answer; how far the start came */
	uint32_t card_sectors, fs_type, cluster, free_mb;	/* fs_type: 1 FAT12, 2 FAT16, 3 FAT32, 4 exFAT; cluster in sectors */
	uint32_t sectors, extents, first;	/* the disk file: its length, in how many pieces, card sector of the first */
	uint32_t made, make_total, verified;	/* making the file: sectors written, of how many, read back and compared */
	uint32_t reads, sec_read, writes, sec_written;		/* what the PC asked for */
	uint32_t card_cmds_r, card_sec_r, card_cmds_w, card_sec_w;	/* what went to the card */
	uint32_t us_r, us_w, max_us_r, max_us_w;
	uint32_t retries, errors, lost, back;	/* card commands repeated; disk calls that failed; card pulled; the same card put back */
	uint32_t last_write_us;			/* TIMER0 at the end of the last write, which is then on the card */
	uint32_t parked;			/* the power switch went off: nothing under way, nothing more is written */
	uint32_t start_us;			/* how long pcdisk_start() took */
	uint32_t n_top, n_pc, list;		/* entries in the card's top folder and in PC; address of struct pd_name[64], [16] */
	uint32_t bad_lba, bad_result;		/* the last command that failed */
} pcdisk_stat_t;
struct pd_name { uint64_t size; uint32_t time, attr; char name[48]; };	/* 64 bytes */
extern pcdisk_stat_t pcdisk_stat;
extern volatile uint32_t pcdisk_off, pcdisk_create, pcdisk_ahead;	/* the probe: 1 = the disk in flash instead; 0 = make nothing, 2 = once, all of the file anew; lines read at once */
extern struct pcdisk_req { volatile uint32_t go, lba, n, result; } pcdisk_req;	/* the probe: go = 1: n (32 at most) sectors straight from the card to list + 16 KB */
/* The whole file from or to the Pi (sd/sdxfer.py, pc.py sdget / sdput). The PC stands still from PX_ENTER on. Blocks are 16 sectors. */
enum { PX_ENTER = 1, PX_SUMS, PX_READ, PX_BEGIN, PX_WRITE, PX_FINISH, PX_LEAVE };
extern struct pcdisk_xfer { volatile uint32_t go, n, result, done, parked, sums, list, data, room, sectors, dirty, on; } pcdisk_xfer;
int pcdisk_xfer_step(uint32_t cmd);	/* 0 = done; else what went wrong */
void pcdisk_service(void);
extern volatile uint32_t pcdisk_stop;		/* the power switch went off */

/* map, data: the disk in flash as disk.S has it. mem: work memory (PSRAM past the cache), at least 1 MB. Returns the sectors of C:, 0 = use the flash */
uint32_t pcdisk_start(const uint32_t *map, const uint8_t *data, uint8_t *mem, uint32_t mem_size);
int pcdisk_io(uint32_t lba, uint32_t n, uint8_t *buf, int write);	/* 0 = good */
extern volatile uint8_t pcdisk_gone;		/* the card was out since the last disk call */
void pcdisk_park(void);
void pcdisk_request(void);

/* pcdisk_board.c, or the test program */
void *pcdisk_hw_fs(void);	/* room for FatFs' FATFS */
bool pcdisk_hw_in(void);			/* card in the socket */
bool pcdisk_hw_was_out(void);			/* the socket was empty for a moment since pcdisk_hw_fresh(): another card may be in it */
void pcdisk_hw_fresh(void);
void pcdisk_hw_restart(void);			/* the next access starts the card from scratch */
uint32_t pcdisk_hw_us(void);
void pcdisk_hw_say(int line, const char *text);	/* on the panel; line 0 clears it first */
void pcdisk_poll(void);				/* between slices */
void pcdisk_screen(const uint8_t *vgabios, uint32_t size);	/* where the letters come from */
void pcdisk_notice(void);			/* no card: says so for a moment before the PC starts */
#endif
