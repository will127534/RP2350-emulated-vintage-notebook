/* Disk image files on the microSD card as extra Mac disks.
 *
 * Put ordinary Mac disk image files in the top folder of a FAT32 or exFAT card (.img .dsk .image .hfs .dc42 .hda, also
 * .iso / .toast / .cdr if they hold a Mac volume; see disk_image_layout.c for the kinds understood). When the card goes in,
 * the first two by name appear on the Mac's desktop, read-write unless the file is read-only on the card. Put Away /
 * dragging to the Trash ejects one; taking the card out and putting it back, or restarting the Mac, brings them all back. The Mac still starts
 * from the disk in flash.
 *
 * A card pulled while a disk is still on the desktop: the Mac keeps the volume and will write its idea of it onto
 * whatever the drive holds next. So a drive the Mac still has a volume for (disc_drive_has_volume) only gets the same
 * volume back: same file name and the same identity in its directory block. Any other file waits for a free drive.
 *
 * Everything here runs on the core that runs the Mac (the disk driver calls op_read / op_write from there), so the Mac
 * stands still while the card is read or written, like a real one with a floppy.
 *
 * Over the debug port: sd_disks_status says what is going on; writing a number to sd_disks_cmd runs a test command
 * (SD_CMD_* below). Formatting a card and creating files on it happen only by those commands. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/timer.h"

#include "hw.h"
#include "ff.h"
#include "f_util.h"
#include "hw_config.h"
#include "sd_card.h"
#include "diskio.h"
#include "spi.h"

#include "disc.h"
#include "umac.h"
#include "disk_image_layout.h"
#include "sd_disks.h"
#include "blank-hfs.h"

#define SD_DRIVES       (DISC_NUM_DRIVES - 1)   /* Mac drives 1.. after the one in flash */
#define LINKMAP_WORDS   66                      /* fast seek: room for 32 fragments of an image file */
#define NAME_MAX_LEN    96

enum { ST_EMPTY, ST_NO_FILESYSTEM, ST_MOUNTED };
enum { SD_CMD_FORMAT = 1,       /* make a new FAT32 / exFAT filesystem on the card: everything on it is lost */
       SD_CMD_BLANK = 2,        /* create "Mac Disk.img", an empty 32 MB Mac volume (blank-hfs.h), unless it is there */
       SD_CMD_COPY_BUILTIN = 3, /* create "Flash Copy.img", a copy of the disk in flash */
       SD_CMD_PRETEND_OUT = 4,  /* behave as if the card had been taken out ... */
       SD_CMD_PRETEND_IN = 5,   /* ... and put back */
       SD_CMD_DELETE = 6,       /* delete the file sd_disks_xfer.name (not one that is on a Mac drive) */
       SD_CMD_PUT = 7,          /* write sd_disks_xfer.len bytes at .addr to the file .name: .append 0 = new file */
       SD_CMD_RESCAN = 8        /* look for image files again and fill free drives */ };

volatile struct sd_disks_status {
        uint32_t state;                 /* ST_* */
        uint32_t card;                  /* card-detect switch: 1 = card in */
        uint32_t mount_result;          /* FRESULT of the last mount */
        uint32_t images;                /* image files on the Mac's drives now */
        uint32_t reads, writes, errors; /* calls from the Mac's disk driver */
        uint32_t cmd_done;              /* last command finished: its number */
        uint32_t cmd_result;            /* its FRESULT */
        uint32_t progress_kb;           /* of a command that writes a file */
        uint32_t size[SD_DRIVES], offset[SD_DRIVES], kind[SD_DRIVES], read_only[SD_DRIVES];
        char name[SD_DRIVES][40];
        uint32_t card_reads;            /* reads that went to the card (the rest came out of the read-ahead) */
        uint32_t exported;              /* the card is a USB drive for a computer now, not ours */
        uint32_t export_blocks;         /* its size in 512-byte blocks then */
        uint32_t export_reads, export_writes, export_errors;    /* card commands for the computer */
        uint32_t recoveries;            /* image files reopened after a card error (the read or write was then repeated) */
} sd_disks_status;
volatile uint32_t sd_disks_cmd;
volatile struct sd_disks_xfer {
        uint32_t addr, len, append;
        char name[NAME_MAX_LEN];
} sd_disks_xfer;

static struct slot {
        FIL fil;
        bool open, read_only, dirty, known;     /* known: name and ident say what this drive last held */
        uint64_t offset;
        uint32_t size;
        uint32_t last_write_us;
        uint8_t ident[10];                      /* from the volume's directory block: creation date, block count and size */
        bool stamp_ok;                          /* the file's date, time and size when this drive last closed it */
        uint32_t stamp_time, stamp_size;
        char name[NAME_MAX_LEN];
        DWORD linkmap[LINKMAP_WORDS];
} slots[SD_DRIVES];

/* Between the card and the Mac's RAM, which is the PSRAM. It also keeps what the last read brought in: a read from the
 * card costs about 2 ms before any data comes, whatever its size, so a program that reads a file 4 KB at a time (the Bad
 * Apple player: 30 reads a second) had this core waiting on the card 15 % of the time with a 2 KB buffer. Any other
 * use of bounce[] must clear ahead_slot. */
static uint8_t bounce[8192];
static struct slot *ahead_slot;         /* whose file bounce[] holds ahead_len bytes of, from ahead_pos; NULL: nothing */
static uint32_t ahead_pos, ahead_len;
static const uint8_t *builtin;
static size_t builtin_size;
static uint32_t state = ST_EMPTY, settle, gone, last_poll_us;
static bool pretend_out, driver_ready;
static bool refill_wanted;              /* a changed file waits for the Mac to put its old disk away */
volatile uint32_t sd_disks_export_request;
static bool exported;                   /* the card belongs to the computer on the USB port: hands off */
static uint32_t xc_lba, xc_n, xc_write_us;      /* bounce[] holds xc_n blocks from xc_lba for the computer */
static bool xc_dirty;                   /* ... which still have to go to the card */

static sd_card_t *card(void) { return sd_get_by_num(0); }

static bool card_in(void)
{
        bool in = !gpio_get(GPIO_SD_CD_N);

        sd_disks_status.card = in;
        return in && !pretend_out && !exported;
}

/* ---------------------------------------------------------------- the Mac's disk driver */

/* After a card error FatFs keeps the file shut: every later read or write of it fails until it is closed and opened
 * again. One error in about 100,000 card commands at 25 MHz froze Bad Apple for good (2026-12-21). So: close, start
 * the card again if the driver has marked it gone, open, rebuild the seek table; the caller then repeats its transfer. */
static bool slot_recover(struct slot *s)
{
        char path[4 + NAME_MAX_LEN];

        ahead_slot = NULL;
        f_close(&s->fil);
        if (card()->m_Status & STA_NOINIT)
                card()->init(card());
        snprintf(path, sizeof(path), "0:/%s", s->name);
        if (f_open(&s->fil, path, s->read_only ? FA_READ : FA_READ | FA_WRITE) != FR_OK)
                return false;
        s->linkmap[0] = LINKMAP_WORDS;
        s->fil.cltbl = s->linkmap;
        if (f_lseek(&s->fil, CREATE_LINKMAP) != FR_OK)
                s->fil.cltbl = NULL;
        sd_disks_status.recoveries++;
        return true;
}

static int slot_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        struct slot *s = ctx;

        if (!s->open)
                goto bad;
        while (len) {
                UINT n, got = 0;

                if (ahead_slot == s && offset >= ahead_pos && offset - ahead_pos < ahead_len) {
                        n = ahead_len - (offset - ahead_pos);
                        if (n > len)
                                n = len;
                        memcpy(data, bounce + (offset - ahead_pos), n);
                        data += n;
                        offset += n;
                        len -= n;
                        continue;
                }
                ahead_slot = NULL;
                if (offset >= s->size)
                        goto bad;
                n = s->size - offset < sizeof(bounce) ? s->size - offset : sizeof(bounce);
                for (int attempt = 0; ; attempt++) {
                        if (f_lseek(&s->fil, s->offset + offset) == FR_OK && f_read(&s->fil, bounce, n, &got) == FR_OK && got == n)
                                break;
                        if (attempt == 3 || !slot_recover(s))
                                goto bad;
                }
                ahead_slot = s;
                ahead_pos = offset;
                ahead_len = n;
                sd_disks_status.card_reads++;
        }
        sd_disks_status.reads++;
        return 0;
bad:
        sd_disks_status.errors++;
        return -1;
}

static int slot_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        struct slot *s = ctx;

        ahead_slot = NULL;
        if (!s->open || s->read_only)
                goto bad;
        if (f_lseek(&s->fil, s->offset + offset) != FR_OK &&
            (!slot_recover(s) || f_lseek(&s->fil, s->offset + offset) != FR_OK))
                goto bad;
        while (len) {
                UINT n = len < sizeof(bounce) ? len : sizeof(bounce), put = 0;

                memcpy(bounce, data, n);
                for (int attempt = 0; ; attempt++) {
                        if ((attempt == 0 || f_lseek(&s->fil, s->offset + offset) == FR_OK) &&
                            f_write(&s->fil, bounce, n, &put) == FR_OK && put == n)
                                break;
                        if (attempt == 3 || !slot_recover(s))
                                goto bad;
                }
                offset += n;
                data += n;
                len -= n;
        }
        s->dirty = true;
        s->last_write_us = time_us_32();
        sd_disks_status.writes++;
        return 0;
bad:
        sd_disks_status.errors++;
        return -1;
}

static void drive_set(int i, bool present)
{
        disc_descr_t d = {0};

        if (present) {
                d.size = slots[i].size;
                d.read_only = slots[i].read_only;
                d.media_present = 1;
                d.op_ctx = &slots[i];
                d.op_read = slot_read;
                d.op_write = slot_write;
        }
        disc_set_media(1 + i, &d);
}

/* ---------------------------------------------------------------- image files */

static int file_read_at(void *ctx, uint64_t pos, uint8_t *buf, unsigned int len)
{
        UINT got = 0;

        return f_lseek(ctx, pos) != FR_OK || f_read(ctx, buf, len, &got) != FR_OK || got != len;
}

static bool image_name(const FILINFO *fi)
{
        static const char *const ext[] = { "img", "dsk", "image", "hfs", "dc42", "hda", "iso", "toast", "cdr" };
        const char *dot = strrchr(fi->fname, '.');

        if ((fi->fattrib & (AM_DIR | AM_HID | AM_SYS)) || fi->fname[0] == '.' || !dot || fi->fsize < 4096)
                return false;
        for (unsigned i = 0; i < count_of(ext); i++)
                if (!strcasecmp(dot + 1, ext[i]))
                        return true;
        return false;
}

static bool on_a_drive(const char *name)
{
        for (int i = 0; i < SD_DRIVES; i++)
                if (slots[i].open && !strcasecmp(slots[i].name, name))
                        return true;
        return false;
}

/* The image file that comes next by name after `after` ("" = the first) and is not on a drive; false if there is none */
static bool next_image(const char *after, char *name, bool *read_only)
{
        DIR dir;
        FILINFO fi;
        bool found = false;

        if (f_opendir(&dir, "0:/") != FR_OK)
                return false;
        while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
                if (!image_name(&fi) || strlen(fi.fname) >= NAME_MAX_LEN || on_a_drive(fi.fname))
                        continue;
                if (strcasecmp(fi.fname, after) > 0 && (!found || strcasecmp(fi.fname, name) < 0)) {
                        strcpy(name, fi.fname);
                        *read_only = fi.fattrib & AM_RDO;
                        found = true;
                }
        }
        f_closedir(&dir);
        return found;
}

/* Put the file on Mac drive 1 + i. must_be: only if it is the volume the drive held before. */
static bool slot_open(int i, const char *name, bool read_only, bool must_be)
{
        struct slot *s = &slots[i];
        char path[4 + NAME_MAX_LEN];
        uint64_t offset = 0, size = 0;
        uint8_t mdb[512], ident[10];
        int kind;

        snprintf(path, sizeof(path), "0:/%s", name);
        if (read_only || f_open(&s->fil, path, FA_READ | FA_WRITE) != FR_OK) {
                read_only = true;
                if (f_open(&s->fil, path, FA_READ) != FR_OK)
                        return false;
        }
        kind = disk_image_layout(file_read_at, &s->fil, f_size(&s->fil), &offset, &size);
        if (kind == DISK_IMAGE_UNKNOWN || size > 0x7ffffe00u || file_read_at(&s->fil, offset + 1024, mdb, 512)) {
                printf("SD: %s: not a Mac disk image this driver knows\n", name);      /* or past what HFS can be */
                f_close(&s->fil);
                return false;
        }
        memcpy(ident, mdb + 2, 4);              /* creation date */
        memcpy(ident + 4, mdb + 18, 6);         /* allocation blocks: how many, how big */
        if (must_be && (!s->known || memcmp(ident, s->ident, sizeof(ident)))) {
                printf("SD: %s is not the disk the Mac still has in drive %d\n", name, 1 + i);
                f_close(&s->fil);
                return false;
        }
        if (must_be && s->stamp_ok) {
                /* The same volume, but the file was written while it was away (the card as a computer's USB drive):
                 * the Mac still holds the old directory in memory and would write it over the new contents. The drive
                 * stays empty until the Mac has put that disk away; then the file comes back as a new disk. */
                FILINFO fi;

                if (f_stat(path, &fi) == FR_OK &&
                    ((((uint32_t)fi.fdate << 16) | fi.ftime) != s->stamp_time || (uint32_t)fi.fsize != s->stamp_size)) {
                        printf("SD: %s was changed while drive %d's disk was still on the Mac: put that disk away first\n", name, 1 + i);
                        f_close(&s->fil);
                        refill_wanted = true;
                        return false;
                }
        }
        /* A table of the file's pieces on the card, so a seek does not walk the FAT from the start each time. Without it
         * (too many pieces) seeks still work, slower. */
        s->linkmap[0] = LINKMAP_WORDS;
        s->fil.cltbl = s->linkmap;
        if (f_lseek(&s->fil, CREATE_LINKMAP) != FR_OK)
                s->fil.cltbl = NULL;

        s->offset = offset;
        s->size = (uint32_t)size;
        s->read_only = read_only;
        s->dirty = false;
        s->open = true;
        ahead_slot = NULL;
        s->known = true;
        memcpy(s->ident, ident, sizeof(ident));
        strcpy(s->name, name);
        sd_disks_status.size[i] = s->size;
        sd_disks_status.offset[i] = (uint32_t)offset;
        sd_disks_status.kind[i] = kind;
        sd_disks_status.read_only[i] = read_only;
        memset((char *)sd_disks_status.name[i], 0, sizeof(sd_disks_status.name[i]));
        strncpy((char *)sd_disks_status.name[i], name, sizeof(sd_disks_status.name[i]) - 1);
        printf("SD: drive %d = %s, %u KB%s\n", 1 + i, name, (unsigned)(s->size / 1024), read_only ? ", read-only" : "");
        drive_set(i, true);
        return true;
}

static void slot_close(int i, bool card_there)
{
        struct slot *s = &slots[i];

        if (!s->open)
                return;
        drive_set(i, false);
        s->stamp_ok = false;
        if (card_there) {
                char path[4 + NAME_MAX_LEN];
                FILINFO fi;

                f_close(&s->fil);       /* writes the file's directory entry back */
                snprintf(path, sizeof(path), "0:/%s", s->name);
                if (f_stat(path, &fi) == FR_OK) {
                        s->stamp_ok = true;
                        s->stamp_time = ((uint32_t)fi.fdate << 16) | fi.ftime;
                        s->stamp_size = (uint32_t)fi.fsize;
                }
        }
        s->open = false;
        ahead_slot = NULL;
        sd_disks_status.size[i] = 0;
        sd_disks_status.name[i][0] = 0;
}

/* Drives without a disk: one the Mac still has a volume for gets that volume back if its file is here; the others get
 * the image files not yet on a drive, in order of name. */
static void fill_drives(void)
{
        ahead_slot = NULL;              /* bounce[] is used below */
        char name[NAME_MAX_LEN] = "", last[NAME_MAX_LEN] = "";
        bool ro = false, kept[SD_DRIVES];
        FILINFO fi;
        uint32_t n = 0;

        for (int i = 0; i < SD_DRIVES; i++) {
                kept[i] = !slots[i].open && disc_drive_has_volume(1 + i);
                if (kept[i] && slots[i].known && f_stat(strcat(strcpy((char *)bounce, "0:/"), slots[i].name), &fi) == FR_OK)
                        slot_open(i, slots[i].name, fi.fattrib & AM_RDO, true);
        }
        for (int i = 0, tries = 0; i < SD_DRIVES; i++) {
                if (slots[i].open || kept[i])
                        continue;
                while (tries++ < 16 && next_image(last, name, &ro)) {
                        strcpy(last, name);
                        if (slot_open(i, name, ro, false))
                                break;
                }
        }
        for (int i = 0; i < SD_DRIVES; i++)
                n += slots[i].open;
        sd_disks_status.images = n;
}

/* ---------------------------------------------------------------- the card */

static void driver_start(void)
{
        if (!driver_ready) {
                set_spi_dma_irq_channel(false, false);  /* DMA_IRQ_0: the sound has DMA_IRQ_1 to itself */
                driver_ready = true;
        }
}

static void card_arrived(void)
{
        FRESULT fr;

        driver_start();
        fr = f_mount(&card()->fatfs, card()->pcName, 1);
        sd_disks_status.mount_result = fr;
        if (fr != FR_OK) {
                printf("SD: no filesystem this firmware reads (%s)\n", FRESULT_str(fr));
                state = ST_NO_FILESYSTEM;
                return;
        }
        state = ST_MOUNTED;
        fill_drives();
        printf("SD: card in, %u image file(s) on the Mac\n", (unsigned)sd_disks_status.images);
}

static void card_left(bool card_there)
{
        for (int i = 0; i < SD_DRIVES; i++)
                slot_close(i, card_there);
        f_unmount(card()->pcName);
        card()->m_Status |= STA_NOINIT;         /* a card put in later starts from scratch */
        state = ST_EMPTY;
        settle = 0;
        gone = 0;
        sd_disks_status.images = 0;
        refill_wanted = false;
        printf("SD: card out\n");
}

/* ---------------------------------------------------------------- the card as a computer's USB drive */

/* Blocks for the computer go through bounce[]: a read brings 16 blocks in one card command (the card takes about 2 ms a
 * command whatever its size), writes are gathered up to 16 in a row and go out together, or 0.1 s after the last one. */
#define XC_BLOCKS       (sizeof(bounce) / 512u)

bool sd_disks_exported(void)
{
        return sd_disks_status.exported;
}

uint32_t sd_export_blocks(void)
{
        return sd_disks_status.exported ? sd_disks_status.export_blocks : 0;
}

bool sd_export_flush(void)
{
        if (xc_dirty) {
                xc_dirty = false;
                sd_disks_status.export_writes++;
                if (xc_n && card()->write_blocks(card(), bounce, xc_lba, xc_n) != SD_BLOCK_DEVICE_ERROR_NONE) {
                        xc_n = 0;
                        sd_disks_status.export_errors++;
                        return false;
                }
        }
        return true;
}

bool sd_export_read(uint32_t lba, uint8_t *dst, uint32_t blocks)
{
        uint32_t total = sd_export_blocks();

        if (lba >= total || blocks > total - lba)
                return false;
        while (blocks) {
                uint32_t n;

                if (xc_n && lba >= xc_lba && lba - xc_lba < xc_n) {
                        n = xc_n - (lba - xc_lba);
                        if (n > blocks)
                                n = blocks;
                        memcpy(dst, bounce + (lba - xc_lba) * 512u, n * 512u);
                        dst += n * 512u;
                        lba += n;
                        blocks -= n;
                        continue;
                }
                if (!sd_export_flush())
                        return false;
                n = total - lba < XC_BLOCKS ? total - lba : XC_BLOCKS;
                xc_n = 0;
                sd_disks_status.export_reads++;
                if (card()->read_blocks(card(), bounce, lba, n) != SD_BLOCK_DEVICE_ERROR_NONE) {
                        sd_disks_status.export_errors++;
                        return false;
                }
                xc_lba = lba;
                xc_n = n;
        }
        return true;
}

bool sd_export_write(uint32_t lba, const uint8_t *src, uint32_t blocks)
{
        uint32_t total = sd_export_blocks();

        if (lba >= total || blocks > total - lba)
                return false;
        while (blocks) {
                if (!(xc_dirty && xc_n < XC_BLOCKS && lba == xc_lba + xc_n)) {  /* not the next block of the run in hand */
                        if (!sd_export_flush())
                                return false;
                        xc_lba = lba;
                        xc_n = 0;
                        xc_dirty = true;
                }
                memcpy(bounce + xc_n * 512u, src, 512);
                xc_n++;
                src += 512;
                lba++;
                blocks--;
                if (xc_n == XC_BLOCKS && !sd_export_flush())
                        return false;
        }
        xc_write_us = time_us_32();
        return true;
}

void sd_export_idle(void)
{
        if (xc_dirty && time_us_32() - xc_write_us > 100000u)
                sd_export_flush();
}

/* From sd_disks_poll(), the Mac's core: give the card away, take it back. */
static void export_poll(void)
{
        bool want = sd_disks_export_request != 0;

        if (want && !exported) {
                if (state != ST_EMPTY)
                        card_left(true);                /* image files closed with their directory entries written */
                exported = true;
                ahead_slot = NULL;
                xc_n = 0;
                xc_dirty = false;
                sd_disks_status.export_blocks = 0;
                if (!gpio_get(GPIO_SD_CD_N) && !pretend_out) {
                        driver_start();
                        if (!(card()->init(card()) & STA_NOINIT))
                                sd_disks_status.export_blocks = (uint32_t)card()->sectors;
                }
                sd_disks_status.exported = 1;
                printf("SD: card handed to USB, %u blocks\n", (unsigned)sd_disks_status.export_blocks);
        } else if (!want && exported) {
                sd_disks_status.exported = 0;
                exported = false;
                xc_n = 0;
                card()->m_Status |= STA_NOINIT;         /* mounted from scratch: the computer may have changed anything */
                state = ST_EMPTY;
                settle = 0;
                printf("SD: card back from USB\n");
        }
}

/* ---------------------------------------------------------------- small files for the settings service */

/* The start of a file in the card's top folder (the Chat program's "Chat Key.txt"). Called from the Mac's
 * core like everything else here. Returns the bytes read, at most room; -1: no card, the card is a computer's USB drive just
 * now, or no such file. Nothing of the contents is printed. */
int sd_disks_read_small(const char *name, uint8_t *buf, unsigned int room)
{
        static FIL f;                   /* not on the stack: this runs inside a Mac trap */
        char path[4 + NAME_MAX_LEN];
        UINT got = 0;
        FRESULT fr;

        if (state != ST_MOUNTED || exported)
                return -1;
        snprintf(path, sizeof(path), "0:/%s", name);
        if (f_open(&f, path, FA_READ) != FR_OK)
                return -1;
        fr = f_read(&f, buf, room, &got);
        f_close(&f);
        return fr == FR_OK ? (int)got : -1;
}

/* ---------------------------------------------------------------- test commands */

static FRESULT write_file(const char *path, BYTE mode, uint32_t bytes, void (*fill)(uint32_t pos, uint8_t *buf, UINT n))
{
        ahead_slot = NULL;              /* bounce[] is used below */
        FIL f;
        FRESULT fr = f_open(&f, path, mode);

        for (uint32_t pos = 0; fr == FR_OK && pos < bytes; ) {
                UINT n = bytes - pos < sizeof(bounce) ? bytes - pos : sizeof(bounce), put = 0;

                fill(pos, bounce, n);
                fr = f_write(&f, bounce, n, &put);
                if (fr == FR_OK && put != n)
                        fr = FR_DENIED;         /* card full */
                pos += n;
                sd_disks_status.progress_kb = pos / 1024;
        }
        if (fr == FR_OK)
                fr = f_close(&f);
        else
                f_close(&f);
        return fr;
}

static uint32_t blank_stamp;

static void fill_blank(uint32_t pos, uint8_t *buf, UINT n)
{
        memset(buf, 0, n);
        for (unsigned i = 0; i < count_of(blank_hfs_blocks); i++) {
                uint32_t at = blank_hfs_blocks[i].block * 512u;

                if (at >= pos && at + 512 <= pos + n) {
                        uint8_t *b = buf + (at - pos);

                        memcpy(b, blank_hfs_blocks[i].data, 512);
                        if (b[0] == 'B' && b[1] == 'D') {       /* a directory block: every disk made here gets its own */
                                b[2] = blank_stamp >> 24;       /* creation date, which is what tells two disks apart */
                                b[3] = blank_stamp >> 16;
                                b[4] = blank_stamp >> 8;
                                b[5] = blank_stamp;
                        }
                }
        }
}

static void fill_builtin(uint32_t pos, uint8_t *buf, UINT n)
{
        memcpy(buf, builtin + pos, n);
}

static void fill_xfer(uint32_t pos, uint8_t *buf, UINT n)
{
        memcpy(buf, (const uint8_t *)(uintptr_t)sd_disks_xfer.addr + pos, n);
}

static void run_command(uint32_t cmd)
{
        FRESULT fr = FR_INVALID_PARAMETER;
        char path[4 + NAME_MAX_LEN];

        sd_disks_status.cmd_done = 0;
        sd_disks_status.progress_kb = 0;
        sd_disks_xfer.name[NAME_MAX_LEN - 1] = 0;
        snprintf(path, sizeof(path), "0:/%s", (const char *)sd_disks_xfer.name);
        switch (cmd) {
        case SD_CMD_PRETEND_OUT:
                pretend_out = true;
                fr = FR_OK;
                break;
        case SD_CMD_PRETEND_IN:
                pretend_out = false;
                fr = FR_OK;
                break;
        case SD_CMD_FORMAT:
                if (!card_in()) {
                        fr = FR_NOT_READY;
                        break;
                }
                if (state != ST_EMPTY)
                        card_left(true);        /* the Mac's drives let go of their files first */
                driver_start();
                {
                        MKFS_PARM opt = { FM_ANY, 0, 0, 0, 0 };

                        f_mount(&card()->fatfs, card()->pcName, 0);     /* f_mkfs wants the drive registered, not read */
                        ahead_slot = NULL;
                        fr = f_mkfs(card()->pcName, &opt, bounce, sizeof(bounce));
                        f_unmount(card()->pcName);
                        card()->m_Status |= STA_NOINIT;
                }
                break;                          /* state is ST_EMPTY: the poll mounts the card again */
        case SD_CMD_BLANK:
        case SD_CMD_COPY_BUILTIN:
        case SD_CMD_DELETE:
        case SD_CMD_PUT:
        case SD_CMD_RESCAN:
                if (state != ST_MOUNTED) {
                        fr = FR_NOT_READY;
                        break;
                }
                fr = FR_OK;
                if (cmd == SD_CMD_BLANK) {
                        blank_stamp = 0xb4a5c000u + time_us_32() / 7u;
                        fr = write_file("0:/Mac Disk.img", FA_CREATE_NEW | FA_WRITE, BLANK_HFS_BYTES, fill_blank);
                } else if (cmd == SD_CMD_COPY_BUILTIN) {
                        fr = !builtin || on_a_drive("Flash Copy.img") ? FR_LOCKED :
                             write_file("0:/Flash Copy.img", FA_CREATE_ALWAYS | FA_WRITE, builtin_size, fill_builtin);
                } else if (cmd == SD_CMD_DELETE) {
                        fr = on_a_drive((const char *)sd_disks_xfer.name) ? FR_LOCKED : f_unlink(path);
                } else if (cmd == SD_CMD_PUT) {
                        fr = on_a_drive((const char *)sd_disks_xfer.name) ? FR_LOCKED :
                             write_file(path, (sd_disks_xfer.append ? FA_OPEN_APPEND : FA_CREATE_ALWAYS) | FA_WRITE,
                                        sd_disks_xfer.len, fill_xfer);
                }
                if (fr == FR_OK && cmd != SD_CMD_PUT)   /* a file being put arrives in pieces: rescan after the last */
                        fill_drives();
                break;
        }
        sd_disks_status.cmd_result = fr;
        sd_disks_status.cmd_done = cmd;
        if (cmd != SD_CMD_PUT || fr != FR_OK)
                printf("SD: command %u: %s\n", (unsigned)cmd, FRESULT_str(fr));
}

/* ---------------------------------------------------------------- */

static void pins(void)
{
        gpio_init(GPIO_SD_CD_N);
        gpio_set_dir(GPIO_SD_CD_N, GPIO_IN);
        gpio_pull_up(GPIO_SD_CD_N);
        /* The two data lines SPI mode does not use must not float */
        gpio_init(GPIO_SD_D1);
        gpio_pull_up(GPIO_SD_D1);
        gpio_init(GPIO_SD_D2);
        gpio_pull_up(GPIO_SD_D2);
}

void sd_disks_init(const uint8_t *image, size_t image_size)
{
        builtin = image;
        builtin_size = image_size;
        pins();
}

/* The start-up screen's line about the card. The files
 * are named in the order fill_drives() will give them to the Mac's drives. Nothing is left open or mounted: the card is
 * taken up again in the ordinary way once the Mac runs. */
volatile struct sd_disks_boot sd_disks_boot;

void sd_disks_peek(void)
{
        char name[NAME_MAX_LEN] = "", next[NAME_MAX_LEN];
        bool ro;
        FRESULT fr;

        sd_disks_boot.files = sd_disks_boot.used = 0;
        pins();
        sleep_ms(2);                            /* the pull-up on the card switch */
        if (gpio_get(GPIO_SD_CD_N)) {
                sd_disks_boot.state = SD_BOOT_NONE;
                return;
        }
        driver_start();
        fr = f_mount(&card()->fatfs, card()->pcName, 1);
        if (fr == FR_OK) {
                while (next_image(name, next, &ro)) {
                        strcpy(name, next);
                        if (sd_disks_boot.files < SD_DRIVES && sd_disks_boot.files < 2) {
                                char *to = (char *)sd_disks_boot.name[sd_disks_boot.files];

                                memset(to, 0, sizeof(sd_disks_boot.name[0]));
                                strncpy(to, name, sizeof(sd_disks_boot.name[0]) - 1);
                                sd_disks_boot.used++;
                        }
                        sd_disks_boot.files++;
                }
        }
        f_unmount(card()->pcName);
        card()->m_Status |= STA_NOINIT;         /* the Mac's start takes the card from scratch */
        printf("SD at start: %s, %u image file(s)\n", fr == FR_OK ? "readable" : FRESULT_str(fr), (unsigned)sd_disks_boot.files);
        sd_disks_boot.state = fr == FR_OK ? SD_BOOT_OK : SD_BOOT_UNREADABLE;
}

void sd_disks_poll(void)
{
        static uint32_t seen_opens;
        uint32_t now = time_us_32(), cmd, ejected, opens;

        if (now - last_poll_us < 100000u)
                return;
        last_poll_us = now;

        /* No long card work while the Mac is writing to its sound chip. Mounting the card half a second after the start (and
         * filling the drives when the ROM opens the disk driver) holds this core for 70 ms: no sound frames in that time, so
         * the output ran dry and the boot chime had a hole of 30 ms right after its attack, at every start (ring and both
         * cores watched through the probe, 2026-12-25). The chime lasts 0.65 s; the Mac looks at the drives seconds later.
         * At most 3 s of waiting in a row. */
        bool asc_busy = false;
#ifdef UMAC_PB100
        {
                extern volatile uint32_t pb_asc_writes;
                static uint32_t asc_seen;
                static uint8_t held;
                uint32_t w = pb_asc_writes;

                asc_busy = w != asc_seen && held < 30u;
                held = asc_busy ? held + 1u : 0u;
                asc_seen = w;
        }
#endif

        /* Disks the Mac has put away: let their files go. They come back when the card does. */
        ejected = umac_disc_consume_eject_mask();
        for (int i = 0; i < SD_DRIVES; i++) {
                if ((ejected & (1u << (1 + i))) && slots[i].open) {
                        printf("SD: the Mac ejected drive %d\n", 1 + i);
                        slot_close(i, true);
                        sd_disks_status.images--;
                }
                if (slots[i].open && slots[i].dirty && now - slots[i].last_write_us > 1000000u) {
                        f_sync(&slots[i].fil);
                        slots[i].dirty = false;
                }
        }

        /* The Mac has started again (Restart, or its error box's Restart): it put the card's disks away on its way down,
         * and without this they stayed out until the card was taken out and put back (seen 2026-12-22). Same as at
         * power-on: the drives are filled now and the Mac mounts them when its Finder is up. */
        opens = disc_driver_opens();
        if (asc_busy && opens != seen_opens)
                opens = seen_opens;             /* next time round */
        if (opens != seen_opens) {
                seen_opens = opens;
                if (state == ST_MOUNTED) {
                        refill_wanted = false;
                        fill_drives();
                        printf("SD: the Mac started again, %u image file(s) on its drives\n", (unsigned)sd_disks_status.images);
                }
        }

        export_poll();
        if (refill_wanted && state == ST_MOUNTED) {
                bool held = false;

                for (int i = 0; i < SD_DRIVES; i++)
                        held |= !slots[i].open && disc_drive_has_volume(1 + i);
                if (!held) {
                        refill_wanted = false;
                        fill_drives();
                }
        }
        cmd = sd_disks_cmd;
        if (cmd) {
                sd_disks_cmd = 0;
                if (exported) {
                        sd_disks_status.cmd_result = FR_LOCKED;         /* the card is a computer's USB drive now */
                        sd_disks_status.cmd_done = cmd;
                } else {
                        run_command(cmd);
                }
        }

        if (state == ST_EMPTY) {
                /* At the first look after the start a card that is in has been in since power-on: taken at once, no half
                 * second of settling. That half second ended in the middle of the ROM's boot chime (see asc_busy above);
                 * now the card is mounted before the chime and before the ROM opens the disk driver. Mounted after that,
                 * the Mac did not take the disks at all at start-up (pb24, 2026-12-25). */
                static bool first_look = true;

                if (!card_in())
                        settle = 0;
                else if ((first_look || ++settle >= 5) && !asc_busy)    /* else half a second after the switch closes */
                        card_arrived();
                first_look = false;
        } else if (card_in()) {
                gone = 0;
        } else if (++gone >= 2) {
                card_left(false);
        }
        sd_disks_status.state = state;
}
