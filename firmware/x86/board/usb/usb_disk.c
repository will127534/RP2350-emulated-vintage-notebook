/* usb_disk.c: a USB stick as the PC's second hard disk, sector for sector. Core 1 (the machine, inside a BIOS disk call) leaves a request and waits, core 0 moves
 * the sectors; the wait always ends: the stick answers, it is pulled out, or the time runs out and the port is switched off and on.
 *
 * DOS finds its drives when it starts and never looks again, and it keeps parts of a hard disk in memory. So:
 * - the disk of the PC is the stick that was there when the PC started; its size and first sectors are remembered (id);
 * - pulled out: every access is an error; back within 5 s (a bad contact): as before; later: it can be read, but not written until the PC is started again,
 *   because somebody may have changed it elsewhere and DOS would write its old tables over that;
 * - another stick: errors, until the PC is started again (Ctrl-Alt-Del will do). */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "tusb.h"
#include "usb.h"

struct usb_disk_stat usb_disk_stat;
#define S usb_disk_stat
#define CHUNK 16u			/* sectors a command: 8 KB */
#define LIMIT_US 6000000u		/* for one command */
#define BACK_MS 5000u

static struct {
	volatile uint32_t state;	/* 0 free, 1 asked by core 1, 2 done */
	uint32_t lba, n; uint8_t *buf; int write; int result;
} rq;
bool __not_in_flash_func(usb_disk_asked)(void) { return rq.state == 1; }
static volatile uint8_t addr;		/* the stick, 0 = none */
static volatile bool fresh;		/* not looked at yet */
static uint32_t gone_ms, part;		/* its first partition */
static bool was_pulled;
static uint8_t sec[512] __attribute__((aligned(4)));

static uint32_t ms(void) { return (uint32_t)(time_us_64() / 1000); }

void tuh_msc_mount_cb(uint8_t a)
{
	if (addr) return;			/* one stick; a second one waits for nothing */
	S.blocks = tuh_msc_get_block_count(a, 0); S.block_size = tuh_msc_get_block_size(a, 0);
	if (a <= CFG_TUH_DEVICE_MAX) usb_stat.dev[a - 1].what |= 0x88;
	S.state = 1; addr = a; fresh = true;
	usb_note(UL_STICK, S.blocks);
}
void usb_disk_gone(void)
{
	if (!addr) return;
	addr = 0; fresh = false; S.state = 0;
	if (S.mode == 1) { gone_ms = ms(); was_pulled = true; }
	S.mode = 0;
	usb_note(UL_STICK_GONE, 0);
}
void tuh_msc_umount_cb(uint8_t a)
{
	if (a && a <= CFG_TUH_DEVICE_MAX) usb_stat.dev[a - 1].what &= ~0x88u;
	if (a == addr) usb_disk_gone();
}

/* ---- core 0: one command, waiting for it while the rest of core 0 goes on */
static volatile uint32_t cmd_done, cmd_no; static volatile uint8_t cmd_status;
static bool done(uint8_t a, tuh_msc_complete_data_t const *d)
{
	(void)a;
	if (d->user_arg != cmd_no) return true;	/* an old one */
	cmd_status = d->csw->signature == MSC_CSW_SIGNATURE ? d->csw->status : 0xff;
	cmd_done = 1;
	return true;
}
static int wait(uint8_t a, bool started)	/* 0 good, 1 the stick says no, 2 gone or stuck */
{
	uint32_t t = time_us_32();
	if (!started) return addr == a ? 1 : 2;
	while (!cmd_done) {
		usb_pause();
		if (addr != a) return 2;
		if (time_us_32() - t > LIMIT_US) {	/* the port off and on: nothing may arrive in the PC's memory after this */
			S.timeouts++; usb_note(UL_STICK_ERR, 0);
			usb_again();
			while (addr == a) usb_pause();
			return 2;
		}
	}
	return cmd_status ? 1 : 0;
}
static int move(uint32_t lba, uint32_t n, uint8_t *b, int write)
{
	static uint8_t sense[20] __attribute__((aligned(4)));
	uint8_t a = addr;
	for (int k = 0; n; ) {
		uint32_t c = n > CHUNK ? CHUNK : n;
		if (!a || addr != a) return 2;
		cmd_no++; cmd_done = 0;
		int r = wait(a, write ? tuh_msc_write10(a, 0, b, lba, c, done, cmd_no) : tuh_msc_read10(a, 0, b, lba, c, done, cmd_no));
		if (r == 2) return 2;
		if (!r) { lba += c; n -= c; b += c * 512; k = 0; continue; }
		if (++k > 2) return 1;
		S.retries++;
		cmd_no++; cmd_done = 0;		/* it wants to be asked why before it goes on */
		if (wait(a, tuh_msc_request_sense(a, 0, sense, done, cmd_no)) == 2) return 2;
	}
	return 0;
}
static uint32_t mix(uint32_t h)
{
	for (int i = 0; i < 512; i++) h = (h ^ sec[i]) * 16777619u;
	return h;
}
static void look(void)				/* who is it: the partition table and the first sector of the first partition (with the volume's number) */
{
	fresh = false;
	if (S.block_size != 512 || !S.blocks || move(0, 1, sec, 0)) { if (addr) S.state = 3; return; }
	uint32_t h = mix(2166136261u ^ S.blocks);
	part = sec[446 + 8] | sec[446 + 9] << 8 | sec[446 + 10] << 16 | (uint32_t)sec[446 + 11] << 24;
	if (sec[510] != 0x55 || sec[511] != 0xaa || part >= S.blocks) part = 0;
	if (part) { if (move(part, 1, sec, 0)) { if (addr) S.state = 3; return; } h = mix(h); }
	if (!addr) return;
	S.id = h; S.state = 2;
	if (S.pc_blocks) {			/* the PC is running with a stick */
		if (S.pc_id != h || S.pc_blocks != S.blocks) S.mode = 3;
		else S.mode = was_pulled && ms() - gone_ms > BACK_MS ? 2 : 1;
	}
}
void usb_disk_task(void)
{
	if (addr && fresh) look();
	if (rq.state != 1) return;
	uint32_t t = ms();
	__dmb();
	int r = S.mode == 1 || (S.mode == 2 && !rq.write) ? move(rq.lba, rq.n, rq.buf, rq.write) : -1;
	if (r > 0) { S.errors++; usb_note(UL_STICK_ERR, rq.lba); } else if (r < 0) S.refused++;
	if (rq.write) { S.writes++; S.sec_w += rq.n; } else { S.reads++; S.sec_r += rq.n; }
	/* the PC changed what the stick is known by (FDISK, FORMAT, LABEL) */
	if (!r && rq.write && (!rq.lba || (part && rq.lba <= part && part - rq.lba < rq.n))) { look(); if (S.state == 2) { S.pc_id = S.id; if (S.mode == 3) S.mode = 1; } }
	t = ms() - t; S.busy_ms += t; if (t > S.max_ms) S.max_ms = t;
	rq.result = r;
	__dmb();
	rq.state = 2;
}

/* ---- core 1 */
int usb_disk_io(uint32_t lba, uint32_t n, uint8_t *buf, int write)
{
	if (S.mode != 1 && (S.mode != 2 || write)) { S.refused++; return 1; }
	rq.lba = lba; rq.n = n; rq.buf = buf; rq.write = write;
	__dmb();
	rq.state = 1;
	while (rq.state != 2) tight_loop_contents();
	__dmb();
	rq.state = 0;
	return rq.result != 0;
}
uint32_t usb_disk_boot(void)
{
	uint32_t t = ms();
	S.pc_blocks = 0; S.mode = 0;
	__dmb();
	while (S.state < 2 && !(S.state == 0 && usb_quiet()) && ms() - t < 1800) sleep_us(200);
	S.waited_ms = ms() - t;
	if (S.state != 2) return 0;
	S.pc_id = S.id; was_pulled = false;
	__dmb();
	S.mode = 1; S.pc_blocks = S.blocks;
	return S.pc_blocks;
}
