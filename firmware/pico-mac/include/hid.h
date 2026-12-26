#ifndef HID_H
#define HID_H

void hid_mouse_init(void);
void hid_mouse_consume(int *dx, int *dy, int *button);
void hid_mouse_inject_move(int dx, int dy);
void hid_mouse_inject_button(int button);
void hid_mouse_set_pad_button(int button);      /* trackpad: pressed together with, not instead of, a USB mouse button */

void hid_app_task(void);                         /* core 0, with usb_task() */
void hid_kbd_backlight_set(int level);           /* 0..8 */
int hid_kbd_backlight_get(void);                 /* -1: never set since power-on */

/* The notebook's keyboard over I2C (src/kbd_i2c.c), and the USB host side going away (src/main.c). */
bool hid_kbd_usb_mounted(void);
void hid_kbd_report(uint8_t modifiers, const uint8_t keys[6]);
void hid_usb_host_gone(void);

#endif
