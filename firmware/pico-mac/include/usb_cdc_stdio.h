#ifndef USB_CDC_STDIO_H
#define USB_CDC_STDIO_H

#include <stdbool.h>

void usb_cdc_stdio_init(void);
void usb_cdc_stdio_set_active(bool active);
void usb_cdc_stdio_task(void);

#endif
