/* Stand-in for TinyUSB's tusb.h on the virtual board: the real TinyUSB type and HID headers, and a simulated
 * host stack (sim/hal/sim_tusb.c) that enumerates the board's USB devices through the modelled USB switches. */
#ifndef _TUSB_H_
#define _TUSB_H_

#include "common/tusb_common.h"
#include "class/hid/hid.h"

/* from TinyUSB host/usbh.h (not included: it pulls in the whole host stack) */
typedef struct {
  uint8_t daddr;
  tusb_desc_interface_t desc;
} tuh_itf_info_t;
#include "class/hid/hid_host.h"

#ifdef __cplusplus
extern "C" {
#endif
bool tusb_init(uint8_t rhport, const tusb_rhport_init_t *rh_init);
bool tusb_inited(void);
void tuh_task(void);
bool tuh_init(uint8_t rhport);
bool tuh_deinit(uint8_t rhport);
bool tuh_inited(void);
bool tuh_mounted(uint8_t dev_addr);
void tuh_mount_cb(uint8_t dev_addr);
void tuh_umount_cb(uint8_t dev_addr);
void tuh_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr);
bool tud_deinit(uint8_t rhport);
bool tud_disconnect(void);
void tud_task(void);
#ifdef __cplusplus
}
#endif
#endif
