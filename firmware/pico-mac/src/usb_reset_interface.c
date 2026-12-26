#include "tusb.h"

#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "device/usbd_pvt.h"

#define RESET_INTERFACE_SUBCLASS 0x00
#define RESET_INTERFACE_PROTOCOL 0x01
#define RESET_REQUEST_BOOTSEL    0x01
#define RESET_REQUEST_FLASH      0x02

static uint8_t reset_itf_num;

static void resetd_init(void)
{
}

static void resetd_reset(uint8_t __unused rhport)
{
        reset_itf_num = 0;
}

static uint16_t resetd_open(uint8_t __unused rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
        TU_VERIFY(TUSB_CLASS_VENDOR_SPECIFIC == itf_desc->bInterfaceClass &&
                  RESET_INTERFACE_SUBCLASS == itf_desc->bInterfaceSubClass &&
                  RESET_INTERFACE_PROTOCOL == itf_desc->bInterfaceProtocol, 0);

        TU_VERIFY(max_len >= sizeof(tusb_desc_interface_t), 0);

        reset_itf_num = itf_desc->bInterfaceNumber;
        return sizeof(tusb_desc_interface_t);
}

static bool resetd_control_xfer_cb(uint8_t __unused rhport, uint8_t stage, tusb_control_request_t const *request)
{
        if (stage != CONTROL_STAGE_SETUP)
                return true;

        if (request->wIndex != reset_itf_num)
                return false;

        if (request->bRequest == RESET_REQUEST_BOOTSEL)
                rom_reset_usb_boot_extra(-1, request->wValue & 0x7f, false);

        if (request->bRequest == RESET_REQUEST_FLASH) {
                watchdog_reboot(0, 0, 100);
                return true;
        }

        return false;
}

static bool resetd_xfer_cb(uint8_t __unused rhport, uint8_t __unused ep_addr,
                           xfer_result_t __unused result, uint32_t __unused xferred_bytes)
{
        return true;
}

static usbd_class_driver_t const resetd_driver = {
#if CFG_TUSB_DEBUG >= 2
        .name = "RESET",
#endif
        .init = resetd_init,
        .reset = resetd_reset,
        .open = resetd_open,
        .control_xfer_cb = resetd_control_xfer_cb,
        .xfer_cb = resetd_xfer_cb,
        .sof = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
        *driver_count = 1;
        return &resetd_driver;
}
