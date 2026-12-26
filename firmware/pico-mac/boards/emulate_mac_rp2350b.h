/*
 * Custom RP2350B board for the evaluation board
 *
 * The header contains only preprocessor directives because it is included by
 * assembler during the Pico SDK build.
 */

#ifndef _BOARDS_EMULATE_MAC_RP2350B_H
#define _BOARDS_EMULATE_MAC_RP2350B_H

pico_board_cmake_set(PICO_PLATFORM, rp2350)

#define EMULATE_MAC_RP2350B

// RP2350B package.
#define PICO_RP2350A 0

// UART routed to the debug probe's UART bridge.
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

// On-board indicator LED.
#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 46
#endif

// Control codec / future board peripherals over I2C0.
#ifndef PICO_DEFAULT_I2C
#define PICO_DEFAULT_I2C 0
#endif
#ifndef PICO_DEFAULT_I2C_SDA_PIN
#define PICO_DEFAULT_I2C_SDA_PIN 4
#endif
#ifndef PICO_DEFAULT_I2C_SCL_PIN
#define PICO_DEFAULT_I2C_SCL_PIN 5
#endif

// The board has 16 MiB flash according to FLASH_DEVINFO on the connected unit.
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

// Use the generic RP2350 stage2 path unless the flash part is identified more
// specifically later.
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

// VBUS is sensed through a divider on GPIO47.
#ifndef PICO_VBUS_PIN
#define PICO_VBUS_PIN 47
#endif

pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif
