/* umac disc emulation
 *
 * Contains a PV wrapper around a cut-down version of Basilisk II's
 * sony.cpp disc driver, with copyright/licence as shown inline below.
 *
 * Remaining (top) code is Copyright 2024 Matt Evans.
 *
 */

#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>

#include "disc.h"
#include "m68k.h"
#include "machw.h"

#ifdef DEBUG
#define DDBG(...)       printf(__VA_ARGS__)
#else
#define DDBG(...)       do {} while(0)
#endif

#define DERR(...)       fprintf(stderr, __VA_ARGS__)

extern void umac_disc_ejected(int drive_index);

#define SONY_VARS_ADDR          0xadbe00
#define SONY_VARS_SIZE          0x100
#define SONY_EXTRA_STATUS_ADDR  (SONY_VARS_ADDR + 0x20)
#define SONY_EVENT_ENTRY_ADDR   (SONY_VARS_ADDR + 0x60)
#define SONY_EVENT_ENTRY_STRIDE 0x20
#define SONY_VARS_DRIVE_COUNT   0x00
#define SONY_VARS_INSERT_MASK   0x02
#define SONY_VARS_DRIVE_NUMS    0x10
#define EVENT_QUEUE_ADDR        0x014a
#define TICKS_ADDR              0x016a
#define MAC_WARM_START_ADDR     0x0cfc
#define MAC_WARM_START_MAGIC    0x574c5343u /* 'WLSC' */
#define DISK_EVENT_CODE         7

enum {  /* EvQEl struct */
        evtQWhat = 6,
        evtQMessage = 8,
        evtQWhen = 12,
        evtQWhere = 16,
        evtQModifiers = 20,
        SIZEOF_EvQEl = 22
};

// B2 decls:
static int16_t SonyOpen(uint32_t pb, uint32_t dce, uint32_t status);
static int16_t SonyPrime(uint32_t pb, uint32_t dce);
static int16_t SonyControl(uint32_t pb, uint32_t dce);
static int16_t SonyStatus(uint32_t pb, uint32_t dce);

static void    SonyInit(disc_descr_t discs[DISC_NUM_DRIVES]);

void    disc_init(disc_descr_t discs[DISC_NUM_DRIVES])
{
        SonyInit(discs);
}

/* This is the entrypoint redirected from the PV .Sony replacement driver.
 * Largely re-uses code from Basilisk!
 */
int     disc_pv_hook(uint8_t opcode)
{
        uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
        uint32_t a1 = m68k_get_reg(NULL, M68K_REG_A1);
        uint32_t a2 = m68k_get_reg(NULL, M68K_REG_A2);
        uint32_t d0 = 0;

        switch(opcode) {
        case 0: // Open
                DDBG("[Disc: OPEN]\n");
                d0 = SonyOpen(ADR24(a0), ADR24(a1), ADR24(a2));
                break;
        case 1: // Prime
                DDBG("[Disc: PRIME]\n");
                d0 = SonyPrime(ADR24(a0), ADR24(a1));
                break;
        case 2: // Control
                DDBG("[Disc: CONTROL]\n");
                d0 = SonyControl(ADR24(a0), ADR24(a1));
                break;
        case 3: // Status
                DDBG("[Disc: STATUS]\n");
                d0 = SonyStatus(ADR24(a0), ADR24(a1));
                break;

        default:
                DERR("[Disc PV op %02x unhandled!]\n", opcode);
                return -1;
        };

        // Return val:
        m68k_set_reg(M68K_REG_D0, d0);
        return 0;
}

////////////////////////////////////////////////////////////////////////////////
// Basilisk II code follows

#define WriteMacInt32(addr, val)        RAM_WR32(addr, val)
#define WriteMacInt16(addr, val)        RAM_WR16(addr, val)
#define WriteMacInt8(addr, val)         RAM_WR8(addr, val)
#define ReadMacInt32(addr)              RAM_RD32(addr)
#define ReadMacInt16(addr)              RAM_RD16(addr)
#define ReadMacInt8(addr)               RAM_RD8(addr)

#define Mac2HostAddr(addr)              (ram_get_base() + ADR24(addr))

// These access host pointers, in BE/unaligned:
#define WriteBEInt32(addr, val)         WRITE_LONG(((uint8_t *)(addr)), 0, val)
#define WriteBEInt16(addr, val)         WRITE_WORD(((uint8_t *)(addr)), 0, val)
#define WriteBEInt8(addr, val)          WRITE_BYTE(((uint8_t *)(addr)), 0, val)

/*
 *  sony.cpp - Replacement .Sony driver (floppy drives)
 *
 *  Basilisk II (C) 1997-2008 Christian Bauer
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

/*
 *  SEE ALSO
 *    Inside Macintosh: Devices, chapter 1 "Device Manager"
 *    Technote DV 05: "Drive Queue Elements"
 *    Technote DV 07: "Forcing Floppy Disk Size to be Either 400K or 800K"
 *    Technote DV 17: "Sony Driver: What Your Sony Drives For You"
 *    Technote DV 23: "Driver Education"
 *    Technote FL 24: "Don't Look at ioPosOffset for Devices"
 */

#include "b2_macos_util.h"


// Struct for each drive
typedef struct sony_drive_info {
        int slot_index;
	int num;			// Drive number
	uint8_t *data;          // If non-zero, direct mapping of block data
        unsigned int size;
	int to_be_mounted;	// Flag: drive must be mounted in accRun
	int read_only;		// Flag: force write protection
	int fixed_media;	// Flag: non-removable fixed image
	int media_present;	// Flag: removable slot currently has media
        int queue_added;         // Flag: drive queue element has been installed
        int event_pending;       // Flag: event queue currently references event_addr
	uint32_t status;	// Mac address of drive status record
	uint32_t event_addr;      // Mac address of per-drive event queue element
	void *op_ctx;
	disc_op_read op_read;   // Callback for read (when data == 0)
	disc_op_write op_write; //  ''    ''    write  ''
} sony_drinfo_t;

// List of drives handled by this driver
static sony_drinfo_t drives[DISC_NUM_DRIVES];
static uint8_t sony_vars[SONY_VARS_SIZE];

/*
 *  Get reference to drive info or drives.end() if not found
 */

static sony_drinfo_t *get_drive_info(int num)
{
        for (int i = 0; i < DISC_NUM_DRIVES; i++) {
                if (drives[i].num == num)
                        return &drives[i];
        }
        return 0;
}

static int drive_has_media(const sony_drinfo_t *info)
{
        if (info->fixed_media)
                return info->size != 0;
        return info->media_present;
}

static int sony_pseudo_contains(uint32_t address, unsigned int size)
{
        uint32_t adr = ADR24(address);

        if (adr < SONY_VARS_ADDR)
                return 0;
        return (adr + size) <= (SONY_VARS_ADDR + SONY_VARS_SIZE);
}

static uint8_t mac_read_u8(uint32_t address)
{
        if (sony_pseudo_contains(address, 1))
                return READ_BYTE(sony_vars, ADR24(address) - SONY_VARS_ADDR);
        return ReadMacInt8(address);
}

static uint32_t mac_read_u32(uint32_t address)
{
        if (sony_pseudo_contains(address, 4))
                return READ_LONG(sony_vars, ADR24(address) - SONY_VARS_ADDR);
        if (!IS_RAM(address))
                return 0;
        return ReadMacInt32(address);
}

static void mac_write_u8(uint32_t address, uint8_t value)
{
        if (sony_pseudo_contains(address, 1)) {
                WRITE_BYTE(sony_vars, ADR24(address) - SONY_VARS_ADDR, value);
                return;
        }
        WriteMacInt8(address, value);
}

static void mac_write_u16(uint32_t address, uint16_t value)
{
        if (sony_pseudo_contains(address, 2)) {
                WRITE_WORD(sony_vars, ADR24(address) - SONY_VARS_ADDR, value);
                return;
        }
        if (!IS_RAM(address))
                return;
        WriteMacInt16(address, value);
}

static void mac_write_u32(uint32_t address, uint32_t value)
{
        if (sony_pseudo_contains(address, 4)) {
                WRITE_LONG(sony_vars, ADR24(address) - SONY_VARS_ADDR, value);
                return;
        }
        if (!IS_RAM(address))
                return;
        WriteMacInt32(address, value);
}

static void mac_copy_out(void *dst, uint32_t src_addr, size_t len)
{
        uint8_t *out = (uint8_t *)dst;

        for (size_t i = 0; i < len; i++)
                out[i] = mac_read_u8(src_addr + (uint32_t)i);
}

/* May a disk-inserted event be queued yet? The ROM's 'WLSC' in WarmStart says so on System 6; System 7 keeps something
 * else in that long, so there a running application (CurApName, a plausible Pascal string: the Finder from then on) does. */
static int has_mac_started(void)
{
        unsigned int n = ReadMacInt8(0x910), c = ReadMacInt8(0x911);

#ifdef UMAC_PB100
        /* The PowerBook 100 ROM writes the warm start mark in its first instructions after a reset, and System 7.1 throws
         * away the events that came before its first program. A disk already in a drive at start got its "inserted" event
         * during the ROM's start and was never shown; only taking it out and putting it in again brought it up. So here "started" is: a program has been running (its name at 0x910, which SonyOpen
         * clears at every start) for two seconds of the Mac's own clock. */
        static uint32_t since;
        uint32_t t = ReadMacInt32(TICKS_ADDR);

        if (!(n >= 1 && n <= 31 && c >= 0x20 && c < 0x80)) {
                since = 0;
                return 0;
        }
        if (!since)
                since = t ? t : 1;
        return t - since >= 120;
#else
        if (ReadMacInt32(MAC_WARM_START_ADDR) == MAC_WARM_START_MAGIC)
                return 1;
        return n >= 1 && n <= 31 && c >= 0x20 && c < 0x80;
#endif
}

static int event_entry_on_queue(uint32_t event_addr)
{
        uint32_t elem = mac_read_u32(EVENT_QUEUE_ADDR + qHead);
        unsigned int limit = 64;

        while (elem && limit--) {
                if (elem == event_addr)
                        return 1;
                elem = mac_read_u32(elem + qLink);
        }
        return 0;
}

static void refresh_event_pending_flags(void)
{
        for (int i = 0; i < DISC_NUM_DRIVES; i++) {
                if (!drives[i].event_pending)
                        continue;
                if (!event_entry_on_queue(drives[i].event_addr))
                        drives[i].event_pending = 0;
        }
}

static void enqueue_disk_event(sony_drinfo_t *info)
{
        uint32_t tail;

        if (info->event_pending)
                return;
        if (!info->event_addr)
                return;

        mac_write_u32(info->event_addr + qLink, 0);
        mac_write_u16(info->event_addr + qType, evType);
        mac_write_u16(info->event_addr + evtQWhat, DISK_EVENT_CODE);
        mac_write_u32(info->event_addr + evtQMessage, (uint16_t)info->num);
        mac_write_u32(info->event_addr + evtQWhen, ReadMacInt32(TICKS_ADDR));
        mac_write_u32(info->event_addr + evtQWhere, 0);
        mac_write_u16(info->event_addr + evtQModifiers, 0);

        tail = mac_read_u32(EVENT_QUEUE_ADDR + qTail);
        if (tail)
                mac_write_u32(tail + qLink, info->event_addr);
        else
                mac_write_u32(EVENT_QUEUE_ADDR + qHead, info->event_addr);
        mac_write_u32(EVENT_QUEUE_ADDR + qTail, info->event_addr);
        info->event_pending = 1;
}

static void queue_mount_event(sony_drinfo_t *info)
{
        if (!info->status || !info->to_be_mounted)
                return;
        if (info->fixed_media)
                return;
        if (!mac_read_u8(info->status + dsDiskInPlace))
                return;
        if (!has_mac_started())
                return;
        if (!info->queue_added)
                return;

        enqueue_disk_event(info);
        info->to_be_mounted = 0;
}

static void queue_mountable_volumes(void)
{
        for (int i = 0; i < DISC_NUM_DRIVES; i++)
                queue_mount_event(&drives[i]);
}

static void sony_add_drive_to_queue(sony_drinfo_t *info)
{
        uint32_t qhdr = 0x308;
        uint32_t elem = info->status + dsQLink;
        uint32_t tail = mac_read_u32(qhdr + qTail);

        if (info->queue_added)
                return;

        mac_write_u32(info->status + dsQLink, 0);
        if (tail)
                mac_write_u32(tail + qLink, elem);
        else
                mac_write_u32(qhdr + qHead, elem);
        mac_write_u32(qhdr + qTail, elem);
        info->queue_added = 1;
}

static void sony_install_extra_drives(void)
{
        for (int drnum = 1; drnum < DISC_NUM_DRIVES; drnum++) {
                if (!drive_has_media(&drives[drnum]))
                        continue;
                sony_add_drive_to_queue(&drives[drnum]);
        }
}

static void sony_drive_apply_media(sony_drinfo_t *info, const disc_descr_t *disc, int queue_mount)
{
        info->data = disc->base;
        info->size = disc->size;
        info->read_only = disc->read_only;
        info->fixed_media = disc->fixed_media;
        info->media_present = disc->media_present;
        info->op_ctx = disc->op_ctx;
        info->op_read = disc->op_read;
        info->op_write = disc->op_write;

        if (!info->status) {
                if (drive_has_media(info) && queue_mount)
                        info->to_be_mounted = 1;
                else if (!drive_has_media(info))
                        info->to_be_mounted = 0;
                return;
        }

        if (drive_has_media(info)) {
                mac_write_u8(info->status + dsDiskInPlace, 1);
                mac_write_u8(info->status + dsWriteProt, info->read_only ? 0xff : 0);
                if (queue_mount)
                        info->to_be_mounted = 1;
        } else {
                mac_write_u8(info->status + dsDiskInPlace, 0);
                mac_write_u8(info->status + dsWriteProt, 0);
                info->to_be_mounted = 0;
        }
}

/*
 *  Initialization
 */

void SonyInit(disc_descr_t discs[DISC_NUM_DRIVES])
{
        memset(sony_vars, 0, sizeof(sony_vars));
        memset(drives, 0, sizeof(drives));
        WRITE_BYTE(sony_vars, SONY_VARS_DRIVE_COUNT, DISC_NUM_DRIVES);

        for (int i = 0; i < DISC_NUM_DRIVES; i++) {
                drives[i].slot_index = i;
                drives[i].event_addr = SONY_EVENT_ENTRY_ADDR + (i * SONY_EVENT_ENTRY_STRIDE);
                sony_drive_apply_media(&drives[i], &discs[i], discs[i].media_present);
        }
}

void disc_poll(void)
{
        refresh_event_pending_flags();
        if (!has_mac_started())
                return;
        sony_install_extra_drives();
        queue_mountable_volumes();
}

/* Does the Mac still hold a volume for this drive: mounted, or kept after its disk went away without being put away?
 * (Volume control blocks from VCBQHdr; one that has lost its disk keeps the drive number in vcbDRefNum instead.)
 * While it does, only that same disk may go back into the drive: the Mac would write its idea of the volume onto
 * whatever is there. */
int disc_drive_has_volume(int drive_index)
{
        uint32_t vcb;
        int n, limit = 32;

        if (drive_index < 0 || drive_index >= DISC_NUM_DRIVES || !drives[drive_index].status || !has_mac_started())
                return 0;
        n = drives[drive_index].num;
        vcb = ADR24(ReadMacInt32(0x356 + qHead));
        while (vcb && IS_RAM(vcb) && limit--) {
                int drv = (int16_t)ReadMacInt16(vcb + 0x48), ref = (int16_t)ReadMacInt16(vcb + 0x4a);

                if (drv == n || (drv == 0 && (ref == n || ref == -n)))
                        return 1;
                vcb = ADR24(ReadMacInt32(vcb + qLink));
        }
        return 0;
}

void disc_set_media(int drive_index, const disc_descr_t *disc)
{
        int old_present;

        if (!disc || drive_index < 0 || drive_index >= DISC_NUM_DRIVES)
                return;

        old_present = drive_has_media(&drives[drive_index]);
        sony_drive_apply_media(&drives[drive_index], disc, disc->media_present && !old_present);
        if (!old_present && drive_has_media(&drives[drive_index]))
                queue_mountable_volumes();
}

/*
 *  Set error code in DskErr
 */

static int16_t set_dsk_err(int16_t err)
{
	DDBG("set_dsk_err(%d)\n", err);
	WriteMacInt16(0x142, err);
	return err;
}

/*
 *  Find first free drive number, starting at num
 */

static int is_drive_number_free(int num)
{
        uint32_t e = ReadMacInt32(0x308 + qHead);
        while (e) {
                uint32_t d = e - dsQLink;
                if ((int)ReadMacInt16(d + dsQDrive) == num)
                        return 0;
                e = ReadMacInt32(e + qLink);
        }
        return 1;
}

int FindFreeDriveNumber(int num)
{
        while (!is_drive_number_free(num))
                num++;
        return num;
}

const int SonyRefNum = -5;                              // RefNum of driver

/*
 *  Driver Open() routine
 */
static uint32_t driver_opens;

/* How often the Mac has opened this driver: once for every start of the Mac, so a change means it has started again. */
uint32_t disc_driver_opens(void)
{
        return driver_opens;
}

int16_t SonyOpen(uint32_t pb, uint32_t dce, uint32_t status)
{
	DDBG("SonyOpen\n");
        int next_drive_num = 1;

        /* A Mac that starts again keeps its memory: the name of the program that ran before the restart is still in
         * CurApName, and has_mac_started() would say yes at once, long before the Finder is there to take a disk.
         * Nothing reads the name this early; the system writes it again when a program starts. */
        driver_opens++;
        WriteMacInt8(0x910, 0);

	// Set up DCE
	WriteMacInt32(dce + dCtlPosition, 0);
	WriteMacInt16(dce + dCtlQHdr + qFlags, (ReadMacInt16(dce + dCtlQHdr + qFlags) & 0xff00) | 3);	// Version number, must be >=3 or System 8 will replace us

	// Set up fake SonyVars
        memset(sony_vars, 0, sizeof(sony_vars));
	WriteMacInt32(0x134, SONY_VARS_ADDR);

	// Clear DskErr
	set_dsk_err(0);

	// Install drives
        for (int drnum = 0; drnum < DISC_NUM_DRIVES; drnum++) {
                sony_drinfo_t *info = &drives[drnum];

                info->num = FindFreeDriveNumber(next_drive_num);
                next_drive_num = info->num + 1;
                info->to_be_mounted = 0;

                // Original code allocated drive status record here (invoked
                // trap to NewPtrSysClear), but our driver does this instead
                // (it's passed in via status parameter), to avoid having to
                // implement invocation of 68K traps/upcalls from sim env.
                if (drnum == 0) {
                        info->status = status;
                        info->queue_added = 1;
                } else {
                        info->status = SONY_EXTRA_STATUS_ADDR + ((drnum - 1) * SIZEOF_DrvSts);
                        info->queue_added = 0;
                }
                DDBG(" DrvSts[%d] at %08x\n", drnum, info->status);

                WRITE_WORD(sony_vars, SONY_VARS_DRIVE_NUMS + (drnum * 2), info->num);
                info->event_pending = 0;

                // Set up drive status
                mac_write_u16(info->status + dsQType, info->fixed_media ? hard20 : sony);
                mac_write_u8(info->status + dsInstalled, 1);
                mac_write_u8(info->status + dsSides, 0xff); // 2 sides
                mac_write_u8(info->status + dsTwoSideFmt, 0xff); //
                mac_write_u8(info->status + dsMFMDrive, 0);
                mac_write_u8(info->status + dsMFMDisk, 0);
                mac_write_u16(info->status + dsQDrive, info->num);
                mac_write_u16(info->status + dsQRefNum, SonyRefNum);

                if (drive_has_media(info)) {
                        mac_write_u8(info->status + dsDiskInPlace, 1);
                        mac_write_u8(info->status + dsWriteProt, info->read_only ? 0xff : 0);
                        if (!info->fixed_media) {
                                DDBG(" disk inserted, flagging for mount\n");
                                info->to_be_mounted = 1;
                        }
                } else {
                        mac_write_u8(info->status + dsDiskInPlace, 0);
                        mac_write_u8(info->status + dsWriteProt, 0);
                }
        }

        (void)pb;

        return noErr;
}


/*
 *  Driver Prime() routine
 */

int16_t SonyPrime(uint32_t pb, uint32_t dce)
{
        DDBG("Disc: PRIME %08x %08x\n", pb, dce);
	WriteMacInt32(pb + ioActCount, 0);

	// Drive valid and disk inserted?
        sony_drinfo_t *info = get_drive_info(ReadMacInt16(pb + ioVRefNum));
        DDBG("- info %p (ref %d)\n", (void *)info, ReadMacInt16(pb + ioVRefNum));
	if (!info)
		return set_dsk_err(nsDrvErr);
	if (!mac_read_u8(info->status + dsDiskInPlace))
		return set_dsk_err(offLinErr);
	mac_write_u8(info->status + dsDiskInPlace, 2);	// Disk accessed

	// Get parameters
	void *buffer = Mac2HostAddr(ReadMacInt32(pb + ioBuffer)); // FIXME
	size_t length = ReadMacInt32(pb + ioReqCount);
	uint32_t position = ReadMacInt32(dce + dCtlPosition);
	if ((length & 0x1ff) || (position & 0x1ff)) {
                DDBG("- Bad param: length 0x%lx, pos 0x%x\n", length, position);
		return set_dsk_err(paramErr);
        }
        if ((position + length) > info->size) {
                DDBG("- Off end: length 0x%lx, pos 0x%x\n", length, position);
		return set_dsk_err(paramErr);
        }

	size_t actual = 0;
	if ((ReadMacInt16(pb + ioTrap) & 0xff) == aRdCmd) {
                DDBG("DISC: READ %ld from +0x%x\n", length, position);
                if (info->data) {
                        DDBG(" (Read buffer: %p)\n", (void *)&info->data[position]);
                        memcpy(buffer, &info->data[position], length);
                } else {
                        if (info->op_read) {
                                DDBG(" (read op into buffer)\n");
                                int r = info->op_read(info->op_ctx, buffer, position, length);
                                if (r < 0)
                                        return set_dsk_err(paramErr);
                        } else {
                                DERR("No disc read strategy!\n");
                                return set_dsk_err(offLinErr);
                        }
                }
                actual = length;

		// Clear TagBuf
		WriteMacInt32(0x2fc, 0);
		WriteMacInt32(0x300, 0);
		WriteMacInt32(0x304, 0);
	} else {
                DDBG("DISC: WRITE %ld to +0x%x\n", length, position);

		// Write
		if (info->read_only)
			return set_dsk_err(wPrErr);

                DDBG("DISC: WRITE %ld to +0x%x\n", length, position);
                if (info->data) {
                        DDBG(" (Write buffer: %p)\n", (void *)&info->data[position]);
                        memcpy(&info->data[position], buffer, length);
                } else {
                        if (info->op_write) {
                                DDBG(" (write op into buffer)\n");
                                int r = info->op_write(info->op_ctx, buffer, position, length);
                                if (r < 0)
                                        return set_dsk_err(paramErr);
                        } else {
                                DERR("No disc write strategy!\n");
                                return set_dsk_err(offLinErr);
                        }
                }
                actual = length;
        }

	// Update ParamBlock and DCE
	WriteMacInt32(pb + ioActCount, actual);
	WriteMacInt32(dce + dCtlPosition, ReadMacInt32(dce + dCtlPosition) + actual);
	return set_dsk_err(noErr);
}

int disc_pseudo_addr_read(uint32_t address, unsigned int size, uint32_t *value)
{
        uint32_t off = ADR24(address) - SONY_VARS_ADDR;

        if (ADR24(address) < SONY_VARS_ADDR || ADR24(address) >= (SONY_VARS_ADDR + SONY_VARS_SIZE))
                return 0;

        switch (size) {
        case 1:
                *value = READ_BYTE(sony_vars, off);
                return 1;
        case 2:
                if ((off + 1) >= SONY_VARS_SIZE)
                        return 0;
                *value = READ_WORD(sony_vars, off);
                return 1;
        case 4:
                if ((off + 3) >= SONY_VARS_SIZE)
                        return 0;
                *value = READ_LONG(sony_vars, off);
                return 1;
        default:
                return 0;
        }
}

int disc_pseudo_addr_write(uint32_t address, unsigned int size, uint32_t value)
{
        uint32_t off = ADR24(address) - SONY_VARS_ADDR;

        if (ADR24(address) < SONY_VARS_ADDR || ADR24(address) >= (SONY_VARS_ADDR + SONY_VARS_SIZE))
                return 0;

        switch (size) {
        case 1:
                WRITE_BYTE(sony_vars, off, value);
                return 1;
        case 2:
                if ((off + 1) >= SONY_VARS_SIZE)
                        return 0;
                WRITE_WORD(sony_vars, off, value);
                return 1;
        case 4:
                if ((off + 3) >= SONY_VARS_SIZE)
                        return 0;
                WRITE_LONG(sony_vars, off, value);
                return 1;
        default:
                return 0;
        }
}


/*
 *  Driver Control() routine
 */

int16_t SonyControl(uint32_t pb, uint32_t dce)
{
	uint16_t code = ReadMacInt16(pb + csCode);
	DDBG("SonyControl %d\n", code);

	// General codes
	switch (code) {
		case 1:		// KillIO (not supported)
			return set_dsk_err(-1);

		case 9:		// Track cache control (ignore, assume that host OS does the caching)
			return set_dsk_err(noErr);

                case 65: {	// Periodic action (accRun, "insert" disks on startup)
                        sony_install_extra_drives();
                        queue_mountable_volumes();
			return set_dsk_err(noErr);
                }
	}

	// Drive valid?
	sony_drinfo_t *info = get_drive_info(ReadMacInt16(pb + ioVRefNum));
	if (!info)
		return set_dsk_err(nsDrvErr);

	// Drive-specific codes
	int16_t err = noErr;
	switch (code) {
		case 5:			// Verify disk
			if (mac_read_u8(info->status + dsDiskInPlace) <= 0) {
				err = offLinErr;
			}
			break;

		case 6:			// Format disk
			if (info->read_only) {
				err = wPrErr;
/*			} else if (ReadMacInt8(info->status + dsDiskInPlace) > 0) {
				if (!SysFormat(info->fh))
					err = writErr;
*/
			} else
				err = offLinErr;
			break;

		case 7:			// Eject
			if (mac_read_u8(info->status + dsDiskInPlace) > 0) {
                                if (info->fixed_media) {
                                        static int warned_fixed = 0;
                                        if (!warned_fixed) {
                                                DERR("DISC: EJECT rejected for fixed image\n");
                                                warned_fixed = 1;
                                        }
                                        err = controlErr;
                                        break;
                                }
#ifdef SIM
                                DERR("DISC: EJECT\n");
//				SysEject(info->fh);
				mac_write_u8(info->status + dsDiskInPlace, 0);
                                info->media_present = 0;
                                umac_disc_ejected(info->slot_index);
#else
                                mac_write_u8(info->status + dsDiskInPlace, 0);
                                info->media_present = 0;
                                umac_disc_ejected(info->slot_index);
#endif
			}
			break;

		case 8:			// Set tag buffer (ignore, not supported)
			break;
#ifdef FUTURE_EXTRA_STUFF
		case 21:		// Get drive icon
			WriteMacInt32(pb + csParam, SonyDriveIconAddr);
			break;

		case 22:		// Get disk icon
			WriteMacInt32(pb + csParam, SonyDiskIconAddr);
			break;
#endif
		case 23:		// Get drive info
			if (info->num == 1) {
				WriteMacInt32(pb + csParam, 0x0004);	// Internal SuperDrive
			} else {
				WriteMacInt32(pb + csParam, 0x0104);	// External SuperDrive
			}
			break;

#ifdef FUTURE_EXTRA_STUFF
		case 0x4350:	// Enable/disable retries ('CP') (not supported)
			break;

		case 0x4744:	// Get raw track data ('GD') (not supported)
			break;

		case 0x5343:	// Format and write to disk ('SC') in one pass, used by DiskCopy to speed things up
			if (!mac_read_u8(info->status + dsDiskInPlace)) {
				err = offLinErr;
			} else if (info->read_only) {
				err = wPrErr;
			} else {
				// Assume that the disk is already formatted and only write the data
				void *data = Mac2HostAddr(ReadMacInt32(pb + csParam + 2));
				size_t actual = Sys_write(info->fh, data, 0, 2880*512);
				if (actual != 2880*512)
					err = writErr;
			}
			break;
#endif
		default:
			DERR("WARNING: Unknown SonyControl(%d)\n", code);
			err = controlErr;
			break;
	}
        (void)dce;

	return set_dsk_err(err);
}


/*
 *  Driver Status() routine
 */

int16_t SonyStatus(uint32_t pb, uint32_t dce)
{
	uint16_t code = ReadMacInt16(pb + csCode);
	DDBG("SonyStatus %d\n", code);

	// Drive valid?
        sony_drinfo_t *info = get_drive_info(ReadMacInt16(pb + ioVRefNum));
	if (!info)
		return set_dsk_err(nsDrvErr);

	int16_t err = noErr;
	switch (code) {
		case 6:			// Return list of supported disk formats
			if (ReadMacInt16(pb + csParam) > 0) {	// At least one entry requested?
				uint32_t adr = ReadMacInt32(pb + csParam + 2);
				WriteMacInt16(pb + csParam, 1);		// 1 format supported
				WriteMacInt32(adr, 2880);			// 2880 sectors
				WriteMacInt32(adr + 4, 0xd2120050);	// DD, 2 heads, 18 secs/track, 80 tracks

				// Upper byte of format flags:
				//  bit #7: number of tracks, sectors, and heads is valid
				//  bit #6: current disk has this format
				//  bit #5: <unused>
				//  bit #4: double density
				//  bits #3..#0: number of heads
			} else {
				err = paramErr;
			}
			break;

		case 8:			// Get drive status
                        mac_copy_out(pb + csParam + ram_get_base(), info->status, 22);
			break;

		case 10:		// Get disk type and MFM info
                        DERR("**** FIXME status op 10\n");
                        // Hack!
			WriteMacInt32(pb + csParam, 0xfe);
                        //ReadMacInt32(info->status + dsMFMDrive) & 0xffffff00 | 0xfe);	// 0xfe = SWIM2 controller
			break;
#ifdef FUTURE_EXTRA_STUFF
		case 0x4350:	// Measure disk speed at a given track ('CP') (not supported)
			break;

		case 0x4456:	// Duplicator (DiskCopy) version supported ('DV'), enables the 'SC' control code above
			WriteMacInt16(pb + csParam, 0x0410);	// Version 4.1 and later
			break;

		case 0x5250:	// Get floppy info record ('RP') (not supported)
			break;
#endif
		case 0x5343:	// Get address header format byte ('SC')
			WriteMacInt8(pb + csParam, 0x02);	// 500 kbit/s (HD) MFM
			break;

		default:
			DERR("WARNING: Unknown SonyStatus(%d)\n", code);
			err = statusErr;
			break;
	}
        (void)dce;

	return set_dsk_err(err);
}
