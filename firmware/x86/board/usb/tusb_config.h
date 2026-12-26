/* tusb_config.h: TinyUSB as a host only. As the Mac firmware's (../../../pico-mac/include/tusb_config.h) except where a line says so. */
#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_
#include <stdint.h>

#define CFG_TUSB_RHPORT0_MODE		OPT_MODE_HOST
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS			OPT_OS_NONE
#endif
#define CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_ALIGN		__attribute__((aligned(4)))

#define CFG_TUH_ENUMERATION_BUFSIZE	256
#define CFG_TUH_HUB			1	/* the one on the board: a hub plugged into a port is not served */
#define CFG_TUH_CDC			0
#define CFG_TUH_VENDOR			0
#define CFG_TUH_DEVICE_MAX		4	/* the hub's ports: 1 - 3 are the three sockets, 4 the notebook's own keyboard */
#define CFG_TUH_HID			8	/* the Mac has 4: its own keyboard takes 2 of them, a keyboard and a mouse with 2 each did not fit */
#ifndef CFG_TUH_MSC
#define CFG_TUH_MSC			1
#endif
#define CFG_TUH_HID_EPIN_BUFSIZE	64
#define CFG_TUH_HID_EPOUT_BUFSIZE	8	/* the Mac has 64; nothing is sent this way (lamps go through the control endpoint) */

/* TinyUSB's own TU_ASSERT stops the processor when a debugger is attached, and here one always is: count, note where, go on */
void usb_assert(void);
#define VNB_ASSERT1(c)		do { if (!(c)) { usb_assert(); return false; } } while (0)
#define VNB_ASSERT2(c, r)	do { if (!(c)) { usb_assert(); return r; } } while (0)
#define TU_ASSERT(...)		TU_GET_3RD_ARG(__VA_ARGS__, VNB_ASSERT2, VNB_ASSERT1, _dummy)(__VA_ARGS__)

/* What the driver met where the original would have called panic() (patch_tusb.py) */
enum { USB_F_SPEED, USB_F_SEQ, USB_F_IRQ, USB_F_BUFFER, USB_F_INACTIVE, USB_F_AVAILABLE, USB_F_N };
extern volatile uint32_t usb_faults[USB_F_N];
#endif
