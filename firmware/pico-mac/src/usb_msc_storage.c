#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/sync.h"
#include "tusb.h"

#include "ff.h"
#include "diskio.h"
#include "f_util.h"

#include "usb_msc_storage.h"

#define USB_MSC_DRIVE_NUM          0
#define USB_MSC_DRIVE_PATH         "0:"
#define USB_MSC_ROOT_PATH          "0:/"
#define USB_MSC_SECTOR_SIZE        512u
#define USB_MSC_IO_MAX_SECTORS     64u
#define USB_MSC_IO_TIMEOUT_MS      5000u
#define USB_MSC_FILE_CACHE_BYTES   (32u * 1024u)
#define USB_MSC_FILE_CACHE_ALIGN   4096u
#define USB_MSC_FILE_READ_CHUNK    4096u

typedef enum {
        USB_MSC_REQ_NONE = 0,
        USB_MSC_REQ_READ,
        USB_MSC_REQ_WRITE,
} usb_msc_req_kind_t;

typedef struct {
        usb_msc_req_kind_t kind;
        uint8_t slot;
        uint8_t *data;
        unsigned int offset;
        unsigned int len;
        int result;
} usb_msc_request_t;

static semaphore_t request_sem;
static semaphore_t response_sem;
static critical_section_t request_lock;
static usb_msc_request_t request;

static FATFS fatfs;
typedef struct {
        FIL file;
        volatile bool open;
        volatile bool read_only;
        volatile uint32_t size;
        uint32_t cursor;
        bool cursor_valid;
        char name[FF_LFN_BUF + 1];
} usb_msc_image_slot_t;
static usb_msc_image_slot_t image_slots[USB_MSC_STORAGE_IMAGE_SLOTS];

static volatile bool storage_present;
static volatile bool storage_mounted;
static volatile bool mount_pending;
static volatile bool unmount_pending;
static volatile bool disk_busy;
static volatile DRESULT disk_result;
static volatile uint8_t active_dev_addr;
static volatile uint8_t pending_mount_dev_addr;
static volatile uint32_t media_generation;
volatile uint32_t debug_usb_req_stage;
volatile uint32_t debug_usb_req_submit_count;
volatile uint32_t debug_usb_req_process_count;
volatile uint32_t debug_usb_req_last_kind;
volatile uint32_t debug_usb_req_last_result;
volatile uint32_t debug_usb_req_wait_loops;
volatile uint32_t debug_usb_file_last_slot;
volatile uint32_t debug_usb_file_last_offset;
volatile uint32_t debug_usb_file_last_len;
volatile uint32_t debug_usb_file_last_seek_fr;
volatile uint32_t debug_usb_file_last_read_fr;
volatile uint32_t debug_usb_file_last_write_fr;
volatile uint32_t debug_usb_file_last_sync_fr;
volatile uint32_t debug_usb_file_last_did_read;
volatile uint32_t debug_usb_file_last_did_write;
volatile uint32_t debug_usb_file_last_open;
volatile uint32_t debug_usb_file_last_mounted;
volatile uint32_t debug_usb_file_last_size;
volatile uint32_t debug_usb_disk_last_result;
static struct {
        bool valid;
        uint8_t slot;
        uint32_t base_offset;
        uint32_t len;
        uint8_t data[USB_MSC_FILE_CACHE_BYTES];
} usb_file_cache;

static int usb_msc_storage_read_fully_core0(usb_msc_image_slot_t *image_slot, uint8_t *dst,
                                            uint32_t len, uint32_t *did_read_out)
{
        uint32_t total = 0u;

        while (total < len) {
                UINT want = (UINT)(len - total);
                UINT did_read = 0u;
                FRESULT fr;

                if (want > USB_MSC_FILE_READ_CHUNK)
                        want = USB_MSC_FILE_READ_CHUNK;

                fr = f_read(&image_slot->file, dst + total, want, &did_read);
                debug_usb_file_last_read_fr = (uint32_t)fr;
                debug_usb_file_last_did_read = total + (uint32_t)did_read;
                if (fr != FR_OK || did_read != want)
                        return -1;

                total += (uint32_t)did_read;
        }

        if (did_read_out)
                did_read_out[0] = total;
        return 0;
}

CFG_TUH_MEM_SECTION static struct {
        TUH_EPBUF_TYPE_DEF(scsi_inquiry_resp_t, inquiry);
} scsi_resp;
CFG_TUH_MEM_SECTION CFG_TUH_MEM_ALIGN static uint8_t disk_io_buf[USB_MSC_SECTOR_SIZE * USB_MSC_IO_MAX_SECTORS];

static bool usb_msc_storage_valid_slot(uint8_t slot)
{
        return slot < USB_MSC_STORAGE_IMAGE_SLOTS;
}

static void usb_msc_storage_invalidate_cache(void)
{
        usb_file_cache.valid = false;
        usb_file_cache.slot = 0xffu;
        usb_file_cache.base_offset = 0u;
        usb_file_cache.len = 0u;
}

static void usb_msc_storage_close_slot_core0(uint8_t slot)
{
        usb_msc_image_slot_t *image_slot;

        if (!usb_msc_storage_valid_slot(slot))
                return;

        image_slot = &image_slots[slot];
        if (image_slot->open) {
                FRESULT fr = f_close(&image_slot->file);
                if (fr != FR_OK)
                        printf("USB MSC close %u %d\n", (unsigned int)slot, fr);
                image_slot->open = false;
                image_slot->read_only = true;
                image_slot->size = 0;
                image_slot->cursor = 0u;
                image_slot->cursor_valid = false;
                image_slot->name[0] = '\0';
                if (usb_file_cache.valid && usb_file_cache.slot == slot)
                        usb_msc_storage_invalidate_cache();
        }
}

static void usb_msc_storage_close_all_core0(void)
{
        for (uint8_t slot = 0; slot < USB_MSC_STORAGE_IMAGE_SLOTS; slot++)
                usb_msc_storage_close_slot_core0(slot);
}

static void usb_msc_storage_unmount_core0(void)
{
        usb_msc_storage_close_all_core0();
        usb_msc_storage_invalidate_cache();

        if (storage_mounted) {
                FRESULT fr = f_unmount(USB_MSC_DRIVE_PATH);
                if (fr != FR_OK)
                        printf("USB MSC unmount %d\n", fr);
        }

        storage_mounted = false;
        media_generation++;
}

static int usb_msc_storage_open_image_core0(uint8_t slot, const char *pattern,
                                            const char *read_only_name,
                                            bool *read_only_out, uint32_t *size_out)
{
        DIR di = {0};
        FILINFO fi = {0};
        char path[FF_LFN_BUF + 8];
        FRESULT fr;
        FSIZE_t image_size;
        bool read_only;
        usb_msc_image_slot_t *image_slot;

        if (!usb_msc_storage_valid_slot(slot))
                return -1;
        image_slot = &image_slots[slot];

        if (!storage_mounted) {
                return -1;
        }

        fr = f_findfirst(&di, &fi, USB_MSC_ROOT_PATH, pattern);
        if (fr != FR_OK || !fi.fname[0]) {
                f_closedir(&di);
                return -1;
        }
        f_closedir(&di);

        if ((unsigned)snprintf(path, sizeof(path), "%s%s", USB_MSC_ROOT_PATH, fi.fname) >= sizeof(path)) {
                puts("USB MSC path long");
                return -1;
        }

        usb_msc_storage_close_slot_core0(slot);

        read_only = !strcmp(fi.fname, read_only_name);
        fr = f_open(&image_slot->file, path,
                    FA_OPEN_EXISTING | FA_READ | (read_only ? 0 : FA_WRITE));
        if (fr != FR_OK && !read_only) {
                fr = f_open(&image_slot->file, path, FA_OPEN_EXISTING | FA_READ);
                if (fr == FR_OK)
                        read_only = true;
        }
        if (fr != FR_OK) {
                printf("USB MSC open %u %d\n", (unsigned int)slot, fr);
                return -1;
        }

        image_size = f_size(&image_slot->file);
        if (image_size > UINT32_MAX) {
                puts("USB MSC image large");
                usb_msc_storage_close_slot_core0(slot);
                return -1;
        }

        image_slot->open = true;
        image_slot->read_only = read_only;
        image_slot->size = (uint32_t)image_size;
        image_slot->cursor = 0u;
        image_slot->cursor_valid = false;
        size_out[0] = (uint32_t)image_size;
        read_only_out[0] = read_only;
        strncpy(image_slot->name, fi.fname, sizeof(image_slot->name) - 1);
        image_slot->name[sizeof(image_slot->name) - 1] = '\0';

        printf("USB MSC slot %u %s R%c\n",
               (unsigned int)slot, fi.fname, read_only ? 'O' : 'W');
        return 0;
}

static int usb_msc_storage_read_core0(uint8_t slot, uint8_t *data, unsigned int offset, unsigned int len)
{
        uint32_t total_read = 0u;
        FRESULT fr;
        usb_msc_image_slot_t *image_slot;

        debug_usb_file_last_slot = slot;
        debug_usb_file_last_offset = offset;
        debug_usb_file_last_len = len;
        if (!usb_msc_storage_valid_slot(slot))
                return -1;
        image_slot = &image_slots[slot];
        debug_usb_file_last_open = image_slot->open ? 1u : 0u;
        debug_usb_file_last_mounted = storage_mounted ? 1u : 0u;
        debug_usb_file_last_size = image_slot->size;

        if (!image_slot->open || !storage_mounted)
                return -1;

        if (len <= USB_MSC_FILE_CACHE_BYTES &&
            usb_file_cache.valid &&
            usb_file_cache.slot == slot &&
            offset >= usb_file_cache.base_offset &&
            (uint64_t)offset + len <= (uint64_t)usb_file_cache.base_offset + usb_file_cache.len) {
                memcpy(data,
                       usb_file_cache.data + (offset - usb_file_cache.base_offset),
                       len);
                debug_usb_file_last_seek_fr = 0u;
                debug_usb_file_last_read_fr = 0u;
                debug_usb_file_last_did_read = len;
                return 0;
        }

        if (len <= USB_MSC_FILE_CACHE_BYTES) {
                uint32_t fill_base = offset & ~(USB_MSC_FILE_CACHE_ALIGN - 1u);
                uint32_t fill_len = image_slot->size - fill_base;

                /* Normal guest boot traffic is mostly forward streaming; when
                 * the next request picks up exactly where the last one ended,
                 * refill the cache from the current file position instead of
                 * seeking back to an aligned boundary and rereading overlap.
                 */
                if (image_slot->cursor_valid && image_slot->cursor == offset)
                        fill_base = offset;

                if (fill_len > USB_MSC_FILE_CACHE_BYTES)
                        fill_len = USB_MSC_FILE_CACHE_BYTES;

                if (!image_slot->cursor_valid || image_slot->cursor != fill_base) {
                        fr = f_lseek(&image_slot->file, fill_base);
                        debug_usb_file_last_seek_fr = (uint32_t)fr;
                        if (fr != FR_OK) {
                                printf("USB MSC rd seek %u %d\n", (unsigned int)slot, fr);
                                usb_msc_storage_invalidate_cache();
                                image_slot->cursor_valid = false;
                                return -1;
                        }
                        image_slot->cursor = fill_base;
                        image_slot->cursor_valid = true;
                } else {
                        debug_usb_file_last_seek_fr = 0u;
                }

                total_read = 0u;
                if (usb_msc_storage_read_fully_core0(image_slot, usb_file_cache.data, fill_len,
                                                     &total_read) != 0) {
                        printf("USB MSC rd %u %u/%u\n",
                               (unsigned int)slot, (unsigned int)total_read, fill_len);
                        usb_msc_storage_invalidate_cache();
                        image_slot->cursor_valid = false;
                        return -1;
                }
                image_slot->cursor = fill_base + total_read;
                image_slot->cursor_valid = true;

                usb_file_cache.valid = true;
                usb_file_cache.slot = slot;
                usb_file_cache.base_offset = fill_base;
                usb_file_cache.len = fill_len;

                memcpy(data,
                       usb_file_cache.data + (offset - fill_base),
                       len);
                return 0;
        }

        fr = f_lseek(&image_slot->file, offset);
        if (!image_slot->cursor_valid || image_slot->cursor != offset) {
                fr = f_lseek(&image_slot->file, offset);
                debug_usb_file_last_seek_fr = (uint32_t)fr;
                if (fr != FR_OK) {
                        printf("USB MSC rd seek %u %d\n", (unsigned int)slot, fr);
                        image_slot->cursor_valid = false;
                        return -1;
                }
                image_slot->cursor = offset;
                image_slot->cursor_valid = true;
        } else {
                debug_usb_file_last_seek_fr = 0u;
        }

        total_read = 0u;
        if (usb_msc_storage_read_fully_core0(image_slot, data, len, &total_read) != 0) {
                printf("USB MSC rd %u %u/%u\n",
                       (unsigned int)slot, (unsigned int)total_read, len);
                image_slot->cursor_valid = false;
                return -1;
        }
        image_slot->cursor = offset + total_read;
        image_slot->cursor_valid = true;

        return 0;
}

static int usb_msc_storage_write_core0(uint8_t slot, const uint8_t *data,
                                       unsigned int offset, unsigned int len)
{
        UINT did_write = 0;
        FRESULT fr;
        usb_msc_image_slot_t *image_slot;

        debug_usb_file_last_slot = slot;
        debug_usb_file_last_offset = offset;
        debug_usb_file_last_len = len;
        if (!usb_msc_storage_valid_slot(slot))
                return -1;
        image_slot = &image_slots[slot];
        debug_usb_file_last_open = image_slot->open ? 1u : 0u;
        debug_usb_file_last_mounted = storage_mounted ? 1u : 0u;
        debug_usb_file_last_size = image_slot->size;

        if (!image_slot->open || !storage_mounted || image_slot->read_only)
                return -1;

        usb_msc_storage_invalidate_cache();

        if (!image_slot->cursor_valid || image_slot->cursor != offset) {
                fr = f_lseek(&image_slot->file, offset);
                debug_usb_file_last_seek_fr = (uint32_t)fr;
                if (fr != FR_OK) {
                        printf("USB MSC wr seek %u %d\n", (unsigned int)slot, fr);
                        image_slot->cursor_valid = false;
                        return -1;
                }
                image_slot->cursor = offset;
                image_slot->cursor_valid = true;
        } else {
                debug_usb_file_last_seek_fr = 0u;
        }

        fr = f_write(&image_slot->file, data, len, &did_write);
        debug_usb_file_last_write_fr = (uint32_t)fr;
        debug_usb_file_last_did_write = (uint32_t)did_write;
        if (fr != FR_OK || did_write != len) {
                printf("USB MSC wr %u %d %u/%u\n",
                       (unsigned int)slot, fr, did_write, len);
                image_slot->cursor_valid = false;
                return -1;
        }
        image_slot->cursor = offset + did_write;
        image_slot->cursor_valid = true;

        fr = f_sync(&image_slot->file);
        debug_usb_file_last_sync_fr = (uint32_t)fr;
        if (fr != FR_OK) {
                printf("USB MSC sync %u %d\n", (unsigned int)slot, fr);
                image_slot->cursor_valid = false;
                return -1;
        }

        return 0;
}

static void usb_msc_storage_process_request_core0(void)
{
        usb_msc_request_t local;

        debug_usb_req_stage = 0x100u;
        critical_section_enter_blocking(&request_lock);
        local = request;
        critical_section_exit(&request_lock);
        debug_usb_req_process_count++;
        debug_usb_req_last_kind = (uint32_t)local.kind;

        switch (local.kind) {
        case USB_MSC_REQ_READ:
                debug_usb_req_stage = 0x110u;
                local.result = usb_msc_storage_read_core0(local.slot, local.data,
                                                          local.offset, local.len);
                break;

        case USB_MSC_REQ_WRITE:
                debug_usb_req_stage = 0x120u;
                local.result = usb_msc_storage_write_core0(local.slot, local.data,
                                                           local.offset, local.len);
                break;

        case USB_MSC_REQ_NONE:
        default:
                debug_usb_req_stage = 0x1f0u;
                local.result = -1;
                break;
        }

        critical_section_enter_blocking(&request_lock);
        request.result = local.result;
        request.kind = USB_MSC_REQ_NONE;
        critical_section_exit(&request_lock);
        debug_usb_req_last_result = (uint32_t)local.result;
        debug_usb_req_stage = 0x1ffu;

        sem_release(&response_sem);
}

static bool usb_msc_storage_submit_request(usb_msc_req_kind_t kind, uint8_t slot, uint8_t *data,
                                           unsigned int offset, unsigned int len)
{
        debug_usb_req_submit_count++;
        debug_usb_req_last_kind = (uint32_t)kind;
        debug_usb_req_stage = 0x10u;
        critical_section_enter_blocking(&request_lock);
        request.kind = kind;
        request.slot = slot;
        request.data = data;
        request.offset = offset;
        request.len = len;
        request.result = -1;
        critical_section_exit(&request_lock);

        debug_usb_req_stage = 0x11u;
        sem_release(&request_sem);
        debug_usb_req_stage = 0x12u;
        sem_acquire_blocking(&response_sem);

        debug_usb_req_stage = 0x13u;
        critical_section_enter_blocking(&request_lock);
        bool ok = request.result == 0;
        critical_section_exit(&request_lock);
        debug_usb_req_stage = 0x14u;
        return ok;
}

static void usb_msc_storage_mount_core0(void)
{
        uint8_t dev_addr = pending_mount_dev_addr;
        uint8_t lun = 0;
        uint32_t block_count;
        uint32_t block_size;
        FRESULT fr;

        if (!storage_present || !dev_addr)
                return;

        block_count = tuh_msc_get_block_count(dev_addr, lun);
        block_size = tuh_msc_get_block_size(dev_addr, lun);

        fr = f_mount(&fatfs, USB_MSC_DRIVE_PATH, 1);
        if (fr != FR_OK) {
                printf("USB MSC mount %d\n", fr);
                storage_mounted = false;
                return;
        }

        storage_mounted = true;

        for (uint8_t slot = 0; slot < USB_MSC_STORAGE_IMAGE_SLOTS; slot++) {
                bool read_only = true;
                uint32_t size = 0;
                char pattern[16];
                char ro_name[16];

                snprintf(pattern, sizeof(pattern), "umac%u*.img", (unsigned int)slot);
                snprintf(ro_name, sizeof(ro_name), "umac%uro.img", (unsigned int)slot);
                (void)usb_msc_storage_open_image_core0(slot, pattern, ro_name,
                                                       &read_only, &size);
        }

        media_generation++;
}

static bool inquiry_complete_cb(uint8_t dev_addr, tuh_msc_complete_data_t const *cb_data)
{
        msc_csw_t const *csw = cb_data->csw;

        if (dev_addr != active_dev_addr)
                return true;

        if (!csw || csw->status != 0) {
                storage_present = false;
                active_dev_addr = 0;
                return false;
        }

        pending_mount_dev_addr = dev_addr;
        mount_pending = true;
        return true;
}

void tuh_msc_mount_cb(uint8_t dev_addr)
{
        uint8_t lun = 0;

        if (active_dev_addr && active_dev_addr != dev_addr) {
                return;
        }

        active_dev_addr = dev_addr;
        storage_present = true;
        if (!tuh_msc_inquiry(dev_addr, lun, &scsi_resp.inquiry, inquiry_complete_cb, 0)) {
                printf("USB MSC inquiry start %u\n", dev_addr);
                storage_present = false;
                active_dev_addr = 0;
        }
}

void tuh_msc_umount_cb(uint8_t dev_addr)
{
        if (dev_addr != active_dev_addr)
                return;

        storage_present = false;
        storage_mounted = false;
        active_dev_addr = 0;
        pending_mount_dev_addr = 0;
        mount_pending = false;
        unmount_pending = true;
}

static bool disk_io_complete(uint8_t dev_addr, tuh_msc_complete_data_t const *cb_data)
{
        (void)dev_addr;
        if (!cb_data || !cb_data->csw || cb_data->csw->status != 0)
                disk_result = RES_ERROR;
        disk_busy = false;
        return true;
}

static DRESULT usb_msc_wait_for_io(void)
{
        absolute_time_t deadline = make_timeout_time_ms(USB_MSC_IO_TIMEOUT_MS);

        debug_usb_req_stage = 0x200u;
        while (disk_busy) {
                debug_usb_req_wait_loops++;
                debug_usb_req_stage = 0x201u;
                tuh_task();
                debug_usb_req_stage = 0x202u;
                if (!storage_present || !active_dev_addr) {
                        disk_result = RES_NOTRDY;
                        disk_busy = false;
                        debug_usb_req_last_result = (uint32_t)RES_NOTRDY;
                        debug_usb_req_stage = 0x2f1u;
                        return RES_NOTRDY;
                }
                if (time_reached(deadline)) {
                        printf("USB MSC I/O timeout dev=%u\n", (unsigned int)active_dev_addr);
                        disk_result = RES_ERROR;
                        disk_busy = false;
                        debug_usb_req_last_result = (uint32_t)RES_ERROR;
                        debug_usb_req_stage = 0x2f2u;
                        return RES_ERROR;
                }
        }

        debug_usb_req_last_result = (uint32_t)disk_result;
        debug_usb_req_stage = 0x2ffu;
        return disk_result;
}

DSTATUS disk_status(BYTE pdrv)
{
        if (pdrv != USB_MSC_DRIVE_NUM)
                return STA_NOINIT;

        return (storage_present && active_dev_addr && tuh_msc_mounted(active_dev_addr)) ? 0 : STA_NODISK;
}

DSTATUS disk_initialize(BYTE pdrv)
{
        return disk_status(pdrv);
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
        uint8_t lun = 0;
        size_t remaining_bytes;

        if (pdrv != USB_MSC_DRIVE_NUM || !storage_present || !active_dev_addr)
                return RES_NOTRDY;
        if (count > UINT16_MAX)
                return RES_PARERR;
        if (tuh_msc_get_block_size(active_dev_addr, lun) != USB_MSC_SECTOR_SIZE)
                return RES_PARERR;

        remaining_bytes = (size_t)count * USB_MSC_SECTOR_SIZE;
        while (count) {
                UINT chunk_count = count > USB_MSC_IO_MAX_SECTORS ? USB_MSC_IO_MAX_SECTORS : count;
                size_t chunk_bytes = (size_t)chunk_count * USB_MSC_SECTOR_SIZE;
                DRESULT io_result;

                disk_result = RES_OK;
                disk_busy = true;
                if (!tuh_msc_read10(active_dev_addr, lun, disk_io_buf, sector, (uint16_t)chunk_count,
                                    disk_io_complete, 0)) {
                        disk_busy = false;
                        return RES_ERROR;
                }

                io_result = usb_msc_wait_for_io();
                debug_usb_disk_last_result = (uint32_t)io_result;
                if (io_result != RES_OK)
                        return io_result;

                memcpy(buff, disk_io_buf, chunk_bytes);
                buff += chunk_bytes;
                sector += chunk_count;
                count -= chunk_count;
                remaining_bytes -= chunk_bytes;
        }

        return remaining_bytes == 0 ? RES_OK : RES_ERROR;
}

#if FF_FS_READONLY == 0
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
        uint8_t lun = 0;
        size_t remaining_bytes;

        if (pdrv != USB_MSC_DRIVE_NUM || !storage_present || !active_dev_addr)
                return RES_NOTRDY;
        if (count > UINT16_MAX)
                return RES_PARERR;
        if (tuh_msc_get_block_size(active_dev_addr, lun) != USB_MSC_SECTOR_SIZE)
                return RES_PARERR;

        remaining_bytes = (size_t)count * USB_MSC_SECTOR_SIZE;
        while (count) {
                UINT chunk_count = count > USB_MSC_IO_MAX_SECTORS ? USB_MSC_IO_MAX_SECTORS : count;
                size_t chunk_bytes = (size_t)chunk_count * USB_MSC_SECTOR_SIZE;
                DRESULT io_result;

                memcpy(disk_io_buf, buff, chunk_bytes);
                disk_result = RES_OK;
                disk_busy = true;
                if (!tuh_msc_write10(active_dev_addr, lun, disk_io_buf, sector, (uint16_t)chunk_count,
                                     disk_io_complete, 0)) {
                        disk_busy = false;
                        return RES_ERROR;
                }

                io_result = usb_msc_wait_for_io();
                debug_usb_disk_last_result = (uint32_t)io_result;
                if (io_result != RES_OK)
                        return io_result;

                buff += chunk_bytes;
                sector += chunk_count;
                count -= chunk_count;
                remaining_bytes -= chunk_bytes;
        }

        return remaining_bytes == 0 ? RES_OK : RES_ERROR;
}
#endif

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
        uint8_t lun = 0;

        if (pdrv != USB_MSC_DRIVE_NUM || !storage_present || !active_dev_addr)
                return RES_NOTRDY;

        switch (cmd) {
        case CTRL_SYNC:
                return RES_OK;

        case GET_SECTOR_COUNT:
                *((DWORD *)buff) = (DWORD)tuh_msc_get_block_count(active_dev_addr, lun);
                return RES_OK;

        case GET_SECTOR_SIZE:
                *((WORD *)buff) = (WORD)tuh_msc_get_block_size(active_dev_addr, lun);
                return RES_OK;

        case GET_BLOCK_SIZE:
                *((DWORD *)buff) = 1;
                return RES_OK;

        default:
                return RES_PARERR;
        }
}

void usb_msc_storage_init(void)
{
        sem_init(&request_sem, 0, 1);
        sem_init(&response_sem, 0, 1);
        critical_section_init(&request_lock);
        for (uint8_t slot = 0; slot < USB_MSC_STORAGE_IMAGE_SLOTS; slot++) {
                image_slots[slot].name[0] = '\0';
                image_slots[slot].size = 0;
                image_slots[slot].cursor = 0u;
                image_slots[slot].cursor_valid = false;
        }
}

void usb_msc_storage_task(void)
{
        if (unmount_pending) {
                unmount_pending = false;
                usb_msc_storage_unmount_core0();
        }

        if (mount_pending) {
                mount_pending = false;
                usb_msc_storage_mount_core0();
        }

        if (sem_try_acquire(&request_sem)) {
                usb_msc_storage_process_request_core0();
        }
}

bool usb_msc_storage_present(void)
{
        return storage_present;
}

bool usb_msc_storage_mounted(void)
{
        return storage_mounted;
}

bool usb_msc_storage_wait_ready(uint32_t timeout_ms)
{
        absolute_time_t until = make_timeout_time_ms(timeout_ms);

        while (!time_reached(until)) {
            if (storage_mounted)
                    return true;
            sleep_ms(10);
        }

        return storage_mounted;
}

uint32_t usb_msc_storage_media_generation(void)
{
        return media_generation;
}

bool usb_msc_storage_image_open(uint8_t slot)
{
        if (!usb_msc_storage_valid_slot(slot))
                return false;
        return image_slots[slot].open;
}

bool usb_msc_storage_image_read_only(uint8_t slot)
{
        if (!usb_msc_storage_valid_slot(slot))
                return true;
        return image_slots[slot].read_only;
}

uint32_t usb_msc_storage_image_size(uint8_t slot)
{
        if (!usb_msc_storage_valid_slot(slot))
                return 0;
        return image_slots[slot].size;
}

const char *usb_msc_storage_image_name(uint8_t slot)
{
        if (!usb_msc_storage_valid_slot(slot))
                return "";
        return image_slots[slot].name;
}

int usb_msc_storage_read_image(uint8_t slot, uint8_t *data, unsigned int offset, unsigned int len)
{
        if (!usb_msc_storage_valid_slot(slot))
                return -1;
        return usb_msc_storage_submit_request(USB_MSC_REQ_READ, slot, data, offset, len) ? 0 : -1;
}

int usb_msc_storage_write_image(uint8_t slot, const uint8_t *data,
                                unsigned int offset, unsigned int len)
{
        if (!usb_msc_storage_valid_slot(slot))
                return -1;
        return usb_msc_storage_submit_request(USB_MSC_REQ_WRITE, slot, (uint8_t *)data,
                                              offset, len) ? 0 : -1;
}
