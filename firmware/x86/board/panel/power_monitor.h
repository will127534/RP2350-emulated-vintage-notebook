/* Notebook mainboard power monitor (review 2026-12-02, F2 / X10 / P6 / P13).
 *
 * The slide switch SW50 drops PWR_SW_NODE; the TPS631000 EN is held up for about 1 s afterwards (C217 / R212), which is
 * the window to put the Sharp panel to standby (LCP-1310002 Table 8-1: STBY, tOFF1 >= 32 ms + 1 V, RESETB low, supply
 * off).  GPIO46 (ADC6) sees PWR_SW_NODE / 2; GPIO40 / GPIO47 (ADC0 / ADC7) see the cells x 0.680.
 */
#ifndef POWER_MONITOR_H
#define POWER_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

void    power_monitor_init(void);
/* Call often from the core-0 loop; it samples at most every 10 ms (slow, per review P13). */
void    power_monitor_poll(void);
/* Last readings in millivolts (0 until the first sample). */
uint32_t power_monitor_switch_node_mv(void);
uint32_t power_monitor_cell_mv(int right);
/* For display: averaged over 4 s, in 10 mV steps that do not flicker; 0 = no cell seen in that bay.  With USB plugged in an
 * empty bay can look like a cell of about 4.2 V (the charger holds its output up); nothing on the board can tell. */
uint32_t power_monitor_cell_shown(int right);

#endif
