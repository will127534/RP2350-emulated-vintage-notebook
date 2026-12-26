/* Notebook mainboard power monitor (review 2026-12-02, F2 / X10 / P6 / P13).  See power_monitor.h.
 *
 * Safety of the logic itself: the switch-off action is only armed after the switch node has been seen ON (above
 * ARM_MV for ARM_SAMPLES samples), so a wrong divider or a missing part can never halt a running machine; it then only
 * logs.  After the panel is put to standby the code waits for the supply to die; if the switch comes back on first, it
 * reboots through the watchdog instead of hanging with a dark panel.
 */
#include "power_monitor.h"

#include <stdio.h>

#include "pico/stdlib.h"
#include "hardware/adc.h"
#include "hardware/watchdog.h"

#include "hw.h"
#include "video.h"

#define SAMPLE_US               10000u          /* 100 conversions a second on the switch node: slow (P13) */
#define CELL_EVERY              50u             /* the cells every 0.5 s */
#define ARM_MV                  2400u           /* switch node above 2.4 V = switch on (VSYS >= 3.0 V) */
#define ARM_SAMPLES             10u
#define OFF_MV                  1200u           /* switch node below 1.2 V = switch off */
#define OFF_SAMPLES             3u              /* 30 ms */
#define CELL_LOW_MV             3300u           /* warn when the higher cell is below 3.3 V */
#define CELL_DIV_NUM            680u            /* VCELL_x at the pin = cell x 0.680 (R286 / R287, R288 / R289) */

#define AVG_N                   8u              /* display value: mean of 8 readings = 4 s */
#define CELL_SEEN_MV            2000u           /* less than this = no cell in the bay */

static uint32_t sw_mv, cell_mv[2];
uint32_t cell_shown[2];                         /* 10 mV steps */
static uint32_t cell_sum[2], cell_n;
static bool armed, cell_warned;
static uint32_t above, below, ticks;
static absolute_time_t next;

static uint32_t read_mv(uint input)
{
        adc_select_input(input);
        (void)adc_read();                       /* settle the sample capacitor after the mux change (32 k sources) */
        return (uint32_t)adc_read() * 3300u / 4095u;
}

void power_monitor_init(void)
{
        adc_init();
        adc_gpio_init(GPIO_PWR_SW_SENSE);       /* function NULL, no pulls, input buffer off (already parked by io_init) */
        adc_gpio_init(GPIO_VCELL_L);
        adc_gpio_init(GPIO_VCELL_R);
        next = make_timeout_time_ms(100);
}

uint32_t power_monitor_switch_node_mv(void)
{
        return sw_mv;
}

uint32_t power_monitor_cell_mv(int right)
{
        return cell_mv[right ? 1 : 0];
}

uint32_t power_monitor_cell_shown(int right)
{
        return cell_shown[right ? 1 : 0];
}

static void average_cells(void)
{
        for (int i = 0; i < 2; i++)
                cell_sum[i] += cell_mv[i];
        if (++cell_n < AVG_N)
                return;
        for (int i = 0; i < 2; i++) {
                uint32_t mv = cell_sum[i] / AVG_N, old = cell_shown[i] * 10u;
                if (mv < CELL_SEEN_MV)
                        cell_shown[i] = 0;
                else if (mv > old + 7u || mv + 7u < old)        /* 5 would be plain rounding; 7 stops it hopping */
                        cell_shown[i] = (mv + 5u) / 10u;
                cell_sum[i] = 0;
        }
        cell_n = 0;
}

static void switch_off(void)
{
        printf("POWER switch off: node %lu mV, panel to standby\n", (unsigned long)sw_mv);
        video_standby();
        /* The regulator stays up for about 1 s more.  If the switch comes back on, start over cleanly. */
        for (;;) {
                sleep_ms(20);
                if (read_mv(GPIO_PWR_SW_SENSE - 40u) * 2u > ARM_MV) {
                        printf("POWER switch on again: reboot\n");
                        watchdog_reboot(0, 0, 10);
                        for (;;)
                                tight_loop_contents();
                }
        }
}

void power_monitor_poll(void)
{
        if (!time_reached(next))
                return;
        next = make_timeout_time_us(SAMPLE_US);

        sw_mv = read_mv(GPIO_PWR_SW_SENSE - 40u) * 2u;          /* R213 / R214 100 k / 100 k */
        if (sw_mv > ARM_MV) {
                below = 0;
                if (!armed && ++above >= ARM_SAMPLES) {
                        armed = true;
                        printf("POWER monitor armed: switch node %lu mV\n", (unsigned long)sw_mv);
                }
        } else {
                above = 0;
                if (sw_mv < OFF_MV && armed && ++below >= OFF_SAMPLES)
                        switch_off();
        }

        if (++ticks % CELL_EVERY == 0u) {
                cell_mv[0] = read_mv(GPIO_VCELL_L - 40u) * 1000u / CELL_DIV_NUM;
                cell_mv[1] = read_mv(GPIO_VCELL_R - 40u) * 1000u / CELL_DIV_NUM;
                average_cells();
                uint32_t hi = cell_mv[0] > cell_mv[1] ? cell_mv[0] : cell_mv[1];
                if (hi > 1000u && hi < CELL_LOW_MV && !cell_warned) {
                        cell_warned = true;
                        printf("POWER cells low: L %lu mV, R %lu mV\n", (unsigned long)cell_mv[0], (unsigned long)cell_mv[1]);
                } else if (hi > CELL_LOW_MV + 100u) {
                        cell_warned = false;
                }
        }
}
