#pragma once
/* Bluetooth LE mouse (HID over GATT) on the ESP32-C3, next to the Wi-Fi station. One mouse is paired at a time; its bond lives
 * in the chip's NVS, and it is reconnected by itself whenever it shows up. State numbers as the RP2350 link and the Mac app know them. */
#include <stdint.h>

enum { BT_NONE = 0,             /* no mouse paired */
       BT_LOOKING = 1,          /* paired, not here now (asleep, off, out of reach) */
       BT_BUSY = 2,             /* connecting / pairing */
       BT_CONNECTED = 3,
       BT_FAILED = 4 };         /* the last pairing did not work: see why */
enum { BT_WHY_NONE = 0, BT_WHY_NO_ANSWER = 1, BT_WHY_REFUSED = 2, BT_WHY_NOT_A_MOUSE = 3,
       BT_WHY_FORGOTTEN = 4 };  /* the paired mouse no longer has our keys (its pairing button was used): it must be paired again */

struct BleStatus { uint8_t state, why; int8_t rssi; char name[33]; };
struct BleDev { char name[33]; int8_t rssi; uint8_t kind; };      /* kind: 1 says it is a mouse, 0 does not say */

/* after NVS and Wi-Fi. changed(): the state moved; scanDone(): ble_found() has the list; mouse(): one report, HID directions
 * (y grows downwards), called from the Bluetooth host task: must not block. */
void ble_start(void (*changed)(), void (*scanDone)(), void (*mouse)(int buttons, int dx, int dy));
void ble_status(BleStatus *out);
void ble_scan();                        /* about 6 s; only devices in pairing mode are listed */
int ble_found(BleDev *out, int max);    /* strongest first; the index is what ble_pair() takes */
void ble_pair(int index);               /* replaces the mouse paired before, once it has worked */
void ble_forget();
void ble_dump();                        /* console: what is known about the connection */
void ble_stacks();                      /* console: stack left in the Bluetooth tasks */
