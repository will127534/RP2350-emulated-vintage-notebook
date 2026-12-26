# Debug connector and Qwiic sockets

All of them are at the back of the notebook, between the hinges.

## J14 DEBUG (JST SH, 12-way)

A "1" printed beside each connector marks pin 1. Every signal is 3.3 V and runs straight to the chip, with no series resistor.

| Pin | Net | Goes to | Use |
|---|---|---|---|
| 1 | `ESP_IO9` | ESP32-C3 GPIO9 | pull low while the ESP32 starts: download mode |
| 2 | `ESP_U0RXD` | ESP32-C3 U0RXD | into the ESP32 |
| 3 | `ESP_U0TXD` | ESP32-C3 U0TXD | out of the ESP32 |
| 4 | `KB_C1` | STM32F042 PA14, SWCLK | also keyboard column 1 |
| 5 | `KB_C0` | STM32F042 PA13, SWDIO | also keyboard column 0 |
| 6 | GND | | |
| 7 | `DBG_RX` | RP2350 GPIO13, UART0 RX | into the RP2350 |
| 8 | `DBG_TX` | RP2350 GPIO12, UART0 TX | out of the RP2350 |
| 9 | `MCU_RUN` | RP2350 RUN | pull low to reset; drive it open-drain only |
| 10 | GND | | |
| 11 | `MCU_SWCLK` | RP2350 SWCLK | |
| 12 | `MCU_SWDIO` | RP2350 SWDIO | |

- **ESP32 reset is not on the connector.** Its enable pin hangs on RP2350 GPIO2, low after a reset. The firmware switches it on; from outside, set GPIO2 through the
  RP2350's debug port.
- **`MCU_RUN` also resets the keyboard chip**, through diode D53. The keyboard chip's own reset does not reach the RP2350.

## J15, J16 QWIIC (JST SH, 4-way)

The usual Qwiic order; both sockets are on the same bus.

| Pin | Net |
|---|---|
| 1 | GND |
| 2 | +3V3, for small loads only |
| 3 | SDA, RP2350 GPIO4 |
| 4 | SCL, RP2350 GPIO5 |

The bus has 10 k pull-ups. Addresses in use: 0x18 (sound codec), 0x42 (keyboard chip), 0x52 (clock), 0x74 (trackpad). The RP2350 is the
master: a second master may only work while the RP2350 leaves the bus alone.
