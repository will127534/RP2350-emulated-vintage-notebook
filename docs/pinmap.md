# RP2350B pin map

| GPIO | Net | Direction | Block | What it is |
|---|---|---|---|---|
| 0 | PSRAM_CS1_N | out | XIP CS1 | PSRAM chip select, 4.7 k pull-up |
| 1 | USB_ID_N | in | | low: a USB device is plugged into port A |
| 2 | ESP_EN | out | | ESP32 enable; low after reset |
| 3 | USB_HOST_EN | out | | high: USB ports feed 5 V out and the RP2350 is the host |
| 4, 5 | I2C0_SDA, I2C0_SCL | io | I2C0 | codec, clock, trackpad, keyboard chip, Qwiic |
| 6, 7 | ESP_UART_TX, ESP_UART_RX | out, in | UART1 | to ESP32 GPIO6, from ESP32 GPIO7 |
| 8 | I2S_DOUT | in | PIO1 | from the codec |
| 9 | I2S_DIN | out | PIO1 | to the codec |
| 10 | I2S_WCLK | out | PIO1 | word clock |
| 11 | I2S_BCLK | out | PIO1 | bit clock |
| 12, 13 | DBG_TX, DBG_RX | out, in | UART0 | debug connector |
| 14 | I2S_MCLK | out | PWM7A | codec master clock |
| 15 | CODEC_INT | in | | headset plugged, unplugged, button; the firmware does not use it and asks the codec over I2C |
| 16 | CODEC_RST_N | out | | |
| 17 | LID_N | in | | lid sensor, low: lid closed |
| 18 | LCD_RESETB | out | | |
| 19 | LCD_CSB | out | | |
| 20 | LCD_RS | out | | |
| 21 | LCD_WR | out | PIO2 | write strobe |
| 22 | ESP_UART_CTS | in | UART1 | from ESP32 GPIO4 |
| 23 to 30 | LCD_D0 to LCD_D7 | out | PIO2 | panel data |
| 31 | PWR_INT_N | in | | clock chip interrupt, 10 k pull-up |
| 32 | SD_CD_N | in | | card detect, uses the chip's own pull-up |
| 33 | LCD_ACK | in | | |
| 34 | SD_CLK | out | SPI0 SCK | through 33 ohm |
| 35 | SD_CMD | io | SPI0 TX | no resistor on the board; the firmware turns on the chip's own pull-ups on CMD and D0 to D2 |
| 36 | SD_D0 | io | SPI0 RX | |
| 37, 38 | SD_D1, SD_D2 | io | | not used by the firmware |
| 39 | SD_D3 | io | GPIO | chip select in SPI mode |
| 40 | VCELL_L | in | ADC | left cell voltage x 0.680 |
| 41 | LCD_OVSYNC | in | | |
| 42 | LCD_VDDL_EN | out | | panel supply |
| 43 | ESP_UART_RTS | out | UART1 | to ESP32 GPIO5 |
| 44 | TP_INT_N | in | | trackpad data ready, active high in spite of its name. R86 pulls it up, so it reads "ready" with no trackpad plugged in |
| 45 | TP_CLICK_N | in | | trackpad button, low: pressed |
| 46 | PWR_SW_SENSE | in | ADC | half of the system voltage, behind the slide switch |
| 47 | VCELL_R | in | ADC | right cell voltage x 0.680 |

PIO blocks: PIO1 = sound (GPIO base 0), PIO2 = display (GPIO base 16). PIO0 is free.

## SD card: what the board can do and what the firmware does

- **Board:** all six SD lines are wired for the card's native 4-bit mode. A bench test read 4,000 blocks at 25 MHz and 8,000 at 50 MHz in that mode without a
  bad block. At 50 MHz only one of three sampling points worked.
- **Firmware:** both emulators and the disk code use the card in **1-bit SPI mode** on SPI0, set to 25 MHz (`firmware/pico-mac/src/sd_hw_config.c`, `firmware/x86/board/sd/sd_hw_config.c`).
  The firmware has no 4-bit driver. The bench test was a read-only test program on PIO0 with GPIO base 16.
