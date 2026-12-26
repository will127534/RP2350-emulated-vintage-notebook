/* Wi-Fi and battery in the Mac's menu bar, drawn into the panel's staging frame: Mac memory is never touched. */
#ifndef MENUBAR_BATTERY_H
#define MENUBAR_BATTERY_H

#include <stdint.h>

/* frame: 800 x 600, 1 bpp, MSB first, 1 = white. left / right: cell voltage in 10 mV steps, 0 = no cell seen.
 * wifi: -1 = show nothing for Wi-Fi, 0 = not connected, 1..4 = signal bars. */
void    menubar_status_draw(uint8_t *frame, uint32_t left, uint32_t right, int wifi);

#endif
