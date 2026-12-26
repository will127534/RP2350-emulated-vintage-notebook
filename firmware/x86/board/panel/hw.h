/*
 * pico-umac pin definitions
 *
 * Copyright 2024 Matt Evans
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef HW_H
#define HW_H

#include "pico.h"       /* brings in the PICO_BOARD header (EMULATE_MAC_RP2350B / VINTAGE_NOTEBOOK_RP2350B) */

#if !defined(GPIO_LED_PIN) && defined(PICO_DEFAULT_LED_PIN)
#define GPIO_LED_PIN    PICO_DEFAULT_LED_PIN    /* the notebook board has no LED */
#endif

/* Pins shared by the eval board (emulate_mac_rp2350b) and the notebook mainboard (vintage_notebook_rp2350b). */
#define GPIO_USB_ID             1
#define GPIO_PSRAM_CS           0

#define GPIO_I2S_DOUT           9
#define GPIO_I2S_DIN            8
/* BCLK and WCLK are the two side-set pins of src/i2s_audio.pio, so they must
 * be adjacent GPIOs, in either order. The default is the eval board's order.
 * A board whose codec is wired the other way round (the notebook mainboard:
 * WCLK on GPIO10, BCLK on GPIO11) defines both in its board header, or on the
 * compiler command line; src/audio.c then picks the matching PIO program.
 */
#ifndef GPIO_I2S_BCLK
#define GPIO_I2S_BCLK           10
#endif
#ifndef GPIO_I2S_WCLK
#define GPIO_I2S_WCLK           11
#endif
#define GPIO_I2S_MCLK           14
#define GPIO_I2S_GPIO           15      /* codec GPIO1 (notebook: CODEC_INT, headset detect INT1) */
#define GPIO_I2S_RST            16

#define GPIO_DBG_TX             12
#define GPIO_DBG_RX             13

#define GPIO_LCD_RESET          18
#define GPIO_LCD_CS             19
#define GPIO_LCD_RS             20
#define GPIO_LCD_WR             21
#define GPIO_LCD_D0             23
#define GPIO_LCD_D1             24
#define GPIO_LCD_D2             25
#define GPIO_LCD_D3             26
#define GPIO_LCD_D4             27
#define GPIO_LCD_D5             28
#define GPIO_LCD_D6             29
#define GPIO_LCD_D7             30
#define GPIO_LCD_OVSYNC         41
#define GPIO_LCD_VDDL_EN        42

#if defined(VINTAGE_NOTEBOOK_RP2350B)
/* Notebook mainboard, from the schematic netlist (hardware/mainboard; table in docs/pinmap.md). The LCD runs in 8-bit mode only: BUSSEL, RD and D8-D15 are strapped on the
 * lid adapter and do not reach the RP2350, so GPIO17, 22 and 31-38 carry other signals. LCD_ACK moved to GPIO33. */
#define LCD_WIDE_BUS_WIRED      0
#define GPIO_LCD_ACK            33

#define GPIO_ESP_EN             2       /* ESP32-C3 EN, no external pull (netlist 2026-11-22): only the RP2350 pad pull-down holds it low until io_init */
#define GPIO_USB_HOST_EN        3       /* host path: USB muxes, TPS61023 5 V boost EN, port switches; 100 k pull-down */
#define GPIO_ESP_UART_TX        6       /* UART1 TX, GPIO_FUNC_UART_AUX */
#define GPIO_ESP_UART_RX        7       /* UART1 RX, GPIO_FUNC_UART_AUX */
#define GPIO_CODEC_INT          GPIO_I2S_GPIO
#define GPIO_LID_N              17      /* DRV5032AJ Hall switch, low = lid closed (moved from GPIO40, power plan 2026-11-15) */
#define GPIO_ESP_UART_CTS       22      /* UART1 CTS */
#define GPIO_PWR_INT_N          31      /* RV-3028 INT only (BQ25895 / MAX17048 removed 2026-11-15), 10 k pull-up */
#define GPIO_SD_CD_N            32      /* microSD card detect, low = card in, internal pull-up */
#define GPIO_SD_CLK             34      /* SPI0 SCK in SPI mode */
#define GPIO_SD_CMD             35      /* SPI0 TX (MOSI) */
#define GPIO_SD_D0              36      /* SPI0 RX (MISO) */
#define GPIO_SD_D1              37
#define GPIO_SD_D2              38
#define GPIO_SD_D3              39      /* CS in SPI mode */
#define GPIO_VCELL_L            40      /* ADC0: left cell voltage x 0.680 (switched 47 k / 100 k divider; 0 V with +3V3 off) */
#define GPIO_ESP_UART_RTS       43      /* UART1 RTS */
#define GPIO_TP_INT             44      /* trackpad RDY, active high */
#define GPIO_TP_CLICK_N         45      /* click switch to GND, internal pull-up */
#define GPIO_PWR_SW_SENSE       46      /* ADC6: slide-switch sense, VSYS/2 (moved from GPIO47, power plan 2026-11-15) */
#define GPIO_VCELL_R            47      /* ADC7: right cell voltage x 0.680 (switched 47 k / 100 k divider; 0 V with +3V3 off) */
#else
/* Eval board (RP2350_Laptop): full 16-bit LCD bus wired to the MCU. */
#define LCD_WIDE_BUS_WIRED      1
#define GPIO_LCD_BUSSEL         17
#define GPIO_LCD_RD             22
#define GPIO_LCD_D8             31
#define GPIO_LCD_D9             32
#define GPIO_LCD_D10            33
#define GPIO_LCD_D11            34
#define GPIO_LCD_D12            35
#define GPIO_LCD_D13            36
#define GPIO_LCD_D14            37
#define GPIO_LCD_D15            38
#define GPIO_LCD_ACK            39

#define GPIO_VBUS_VSENSE        47
#endif

#define GPIO_VID_DATA   GPIO_VID_BASE
#define GPIO_VID_VS     (GPIO_VID_DATA + 1)
#define GPIO_VID_CLK    (GPIO_VID_VS + 1)
#define GPIO_VID_HS     (GPIO_VID_CLK + 1)

#endif
