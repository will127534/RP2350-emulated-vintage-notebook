#ifndef USB_MSC_STORAGE_H
#define USB_MSC_STORAGE_H

#include <stdbool.h>
#include <stdint.h>

#define USB_MSC_STORAGE_IMAGE_SLOTS 3

void usb_msc_storage_init(void);
void usb_msc_storage_task(void);

bool usb_msc_storage_present(void);
bool usb_msc_storage_mounted(void);
bool usb_msc_storage_wait_ready(uint32_t timeout_ms);
uint32_t usb_msc_storage_media_generation(void);

bool usb_msc_storage_image_open(uint8_t slot);
bool usb_msc_storage_image_read_only(uint8_t slot);
uint32_t usb_msc_storage_image_size(uint8_t slot);
const char *usb_msc_storage_image_name(uint8_t slot);

int usb_msc_storage_read_image(uint8_t slot, uint8_t *data, unsigned int offset, unsigned int len);
int usb_msc_storage_write_image(uint8_t slot, const uint8_t *data, unsigned int offset, unsigned int len);

#endif
