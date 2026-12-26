#include <string.h>

#include "pico/unique_id.h"
#include "tusb.h"

#define RESET_INTERFACE_SUBCLASS 0x00
#define RESET_INTERFACE_PROTOCOL 0x01

#define USB_VID                 0x2E8A
#define USB_PID                 0x0009
#define USB_BCD                 0x0200

#define USB_STR_MANUFACTURER    0x01
#define USB_STR_PRODUCT         0x02
#define USB_STR_SERIAL          0x03
#define USB_STR_CDC             0x04
#define USB_STR_RESET           0x05

#define USB_CDC_ITF             0
#define USB_RESET_ITF           2
#if PICO_UMAC_USB_DEVICE_SD
#define USB_MSC_ITF             3       /* the microSD card (src/usb_msc_sd.c) */
#define USB_ITF_COUNT           4
#define USB_STR_MSC             0x06
#define USB_MSC_EP_OUT          0x03
#define USB_MSC_EP_IN           0x83
#else
#define USB_ITF_COUNT           3
#endif

#define USB_CDC_EP_NOTIF        0x81
#define USB_CDC_EP_OUT          0x02
#define USB_CDC_EP_IN           0x82

#define TUD_RPI_RESET_DESCRIPTOR(_itfnum, _stridx) \
        9, TUSB_DESC_INTERFACE, _itfnum, 0, 0, TUSB_CLASS_VENDOR_SPECIFIC, \
                RESET_INTERFACE_SUBCLASS, RESET_INTERFACE_PROTOCOL, _stridx

static const tusb_desc_device_t desc_device = {
        .bLength = sizeof(tusb_desc_device_t),
        .bDescriptorType = TUSB_DESC_DEVICE,
        .bcdUSB = USB_BCD,
        .bDeviceClass = TUSB_CLASS_MISC,
        .bDeviceSubClass = MISC_SUBCLASS_COMMON,
        .bDeviceProtocol = MISC_PROTOCOL_IAD,
        .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
        .idVendor = USB_VID,
        .idProduct = USB_PID,
        .bcdDevice = 0x0100,
        .iManufacturer = USB_STR_MANUFACTURER,
        .iProduct = USB_STR_PRODUCT,
        .iSerialNumber = USB_STR_SERIAL,
        .bNumConfigurations = 1,
};

enum {
#if PICO_UMAC_USB_DEVICE_SD
        CONFIG_TOTAL_LEN = TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + 9 + TUD_MSC_DESC_LEN,
#else
        CONFIG_TOTAL_LEN = TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + 9,
#endif
};

static const uint8_t desc_configuration[] = {
        TUD_CONFIG_DESCRIPTOR(1, USB_ITF_COUNT, 0, CONFIG_TOTAL_LEN, 0, 100),
        TUD_CDC_DESCRIPTOR(USB_CDC_ITF, USB_STR_CDC,
                           USB_CDC_EP_NOTIF, 8,
                           USB_CDC_EP_OUT, USB_CDC_EP_IN, 64),
        TUD_RPI_RESET_DESCRIPTOR(USB_RESET_ITF, USB_STR_RESET),
#if PICO_UMAC_USB_DEVICE_SD
        TUD_MSC_DESCRIPTOR(USB_MSC_ITF, USB_STR_MSC, USB_MSC_EP_OUT, USB_MSC_EP_IN, 64),
#endif
};

static char serial_string[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];

static const char *const string_desc_arr[] = {
        [USB_STR_MANUFACTURER] = "pico-mac",
        [USB_STR_PRODUCT] = "Pico Micro Mac",
        [USB_STR_SERIAL] = serial_string,
        [USB_STR_CDC] = "Console",
        [USB_STR_RESET] = "Reset",
#if PICO_UMAC_USB_DEVICE_SD
        [USB_STR_MSC] = "microSD card",
#endif
};

uint8_t const *tud_descriptor_device_cb(void)
{
        return (const uint8_t *)&desc_device;
}

uint8_t const *tud_descriptor_configuration_cb(__unused uint8_t index)
{
        return desc_configuration;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, __unused uint16_t langid)
{
        static uint16_t desc_str[32];
        size_t chr_count;

        if (!serial_string[0])
                pico_get_unique_board_id_string(serial_string, sizeof(serial_string));

        if (index == 0) {
                desc_str[1] = 0x0409;
                chr_count = 1;
        } else {
                if (index >= TU_ARRAY_SIZE(string_desc_arr))
                        return NULL;

                const char *str = string_desc_arr[index];
                if (!str)
                        return NULL;

                chr_count = strlen(str);
                if (chr_count > TU_ARRAY_SIZE(desc_str) - 1)
                        chr_count = TU_ARRAY_SIZE(desc_str) - 1;

                for (size_t i = 0; i < chr_count; i++)
                        desc_str[1 + i] = str[i];
        }

        desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
        return desc_str;
}
