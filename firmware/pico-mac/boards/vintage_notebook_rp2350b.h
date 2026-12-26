/*
 * Vintage notebook mainboard (hardware\mainboard), RP2350B.
 *
 * Pin assignments follow the netlist of the mainboard schematic (hardware/mainboard) and
 * docs/pinmap.md; the per-board GPIO list is in include/hw.h.
 * Differences from emulate_mac_rp2350b (the author's earlier test board, "the eval board") that matter here:
 *  - GPIO46 is the slide-switch sense (ADC6) and GPIO47 the right cell voltage (ADC7), not VBUS, so PICO_VBUS_PIN is not set.
 *  - The flash is a W25Q128JVSIQ (16 MB) and the PSRAM an ISSI IS66WVS16M8FBLL-104NLI (16 MB, 104 MHz max).
 *
 * The header contains only preprocessor directives because it is included by
 * assembler during the Pico SDK build.
 */

#ifndef _BOARDS_VINTAGE_NOTEBOOK_RP2350B_H
#define _BOARDS_VINTAGE_NOTEBOOK_RP2350B_H

pico_board_cmake_set(PICO_PLATFORM, rp2350)

#define VINTAGE_NOTEBOOK_RP2350B

// RP2350B package.
#define PICO_RP2350A 0

// UART0 on the side-edge debug connector J11 (GPIO12 TX, GPIO13 RX).
#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 12
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 13
#endif
#ifndef PICO_DEFAULT_UART_BAUD_RATE
#define PICO_DEFAULT_UART_BAUD_RATE 115200
#endif

// No status LED on this board. GPIO46 is PWR_SW_SENSE (ADC6, switch node / 2 through
// R213 / R214 100 k): driving it would back-feed the switch node and, through D52 / R211, hold the TPS631000 EN
// (TPS_EN) high, so the slide switch could not turn the notebook off. Do not define PICO_DEFAULT_LED_PIN.

// I2C0: codec 0x18, keyboard chip 0x42, RV-3028 0x52, trackpad module 0x74.
#ifndef PICO_DEFAULT_I2C
#define PICO_DEFAULT_I2C 0
#endif
#ifndef PICO_DEFAULT_I2C_SDA_PIN
#define PICO_DEFAULT_I2C_SDA_PIN 4
#endif
#ifndef PICO_DEFAULT_I2C_SCL_PIN
#define PICO_DEFAULT_I2C_SCL_PIN 5
#endif

// W25Q128JVSIQ, 16 MB.
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

// ISSI IS66WVS16M8FBLL-104NLI PSRAM on XIP CS1 (GPIO0): 16 MB, CS low time tCEM <= 4 us (DS rev A p.29), SCK <= 104 MHz
// (PICO_UMAC_PSRAM_TARGET_SCK_HZ defaults to 100 MHz). Used by src/rp2_psram.c.
#define PICO_UMAC_PSRAM_ISSI_BYTES (16u * 1024u * 1024u)
#define PICO_UMAC_PSRAM_TCEM_NS 4000u

// I2S clocks are wired the other way round from the eval board (docs/pinmap.md, GPIO10 and 11).
#define GPIO_I2S_WCLK 10
#define GPIO_I2S_BCLK 11

pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif
