/*
 * The microSD card as a USB drive, while this board is a USB device (notebook, on request: see usb_device_request in main.c).
 *
 * TinyUSB's mass-storage callbacks, passed to the block functions in sd_disks.c, which has let go of the card first
 * (its image files closed, the filesystem unmounted). Runs inside tud_task() on core 0.
 */
#include <string.h>
#include "tusb.h"
#include "sd_disks.h"

#if CFG_TUD_MSC

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4])
{
        (void)lun;
        memcpy(vendor_id, "Notebook", 8);
        memcpy(product_id, "microSD card    ", 16);
        memcpy(product_rev, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
        if (!sd_export_blocks()) {
                tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0x00);       /* medium not present */
                return false;
        }
        return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
        (void)lun;
        *block_count = sd_export_blocks();
        *block_size = 512;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
        (void)lun; (void)power_condition; (void)start; (void)load_eject;
        sd_export_flush();
        return true;
}

bool tud_msc_prevent_allow_medium_removal_cb(uint8_t lun, uint8_t prohibit_removal, uint8_t control)
{
        (void)lun; (void)prohibit_removal; (void)control;
        sd_export_flush();
        return true;
}

bool tud_msc_is_writable_cb(uint8_t lun)
{
        (void)lun;
        return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize)
{
        if (offset || (bufsize & 511u) || !sd_export_read(lba, buffer, bufsize / 512u)) {
                tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x11, 0x00);    /* unrecovered read error */
                return -1;
        }
        return (int32_t)bufsize;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize)
{
        if (offset || (bufsize & 511u) || !sd_export_write(lba, buffer, bufsize / 512u)) {
                tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0x00);    /* write error */
                return -1;
        }
        return (int32_t)bufsize;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
        (void)buffer; (void)bufsize;
        if (scsi_cmd[0] == 0x35) {              /* SYNCHRONIZE CACHE (10) */
                return sd_export_flush() ? 0 : -1;
        }
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);         /* invalid command */
        return -1;
}

#endif
