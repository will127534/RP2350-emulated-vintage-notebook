/* Stand-in for TinyUSB host/hcd.h: only the event IDs (values as TinyUSB's hcd_eventid_t). */
#ifndef _TUSB_HCD_H_
#define _TUSB_HCD_H_
#include "tusb.h"
typedef enum {
  HCD_EVENT_DEVICE_ATTACH,
  HCD_EVENT_DEVICE_REMOVE,
  HCD_EVENT_XFER_COMPLETE,
  USBH_EVENT_FUNC_CALL,
  HCD_EVENT_COUNT
} hcd_eventid_t;
#endif
