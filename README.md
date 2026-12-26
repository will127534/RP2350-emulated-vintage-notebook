# RP2350 emulated vintage notebook

A small notebook computer built around one RP2350B microcontroller. It emulates two machines, picked at power-on:

- a **Macintosh PowerBook 100** (68000, 8 MB of memory) running System 7.1
- a **386 PC with a 387** running MS-DOS and Windows 3.1

Both draw on a 6-inch, 800 x 600 Sharp Memory LCD.

| | |
|---|---|
| ![The notebook in two hands, a web page open on the Mac](docs/images/photo_in_hands.jpg) | ![The mainboard and speakers in the open case](docs/images/photo_mainboard.jpg) |
| The Mac side, with a web page open | The mainboard and both speakers in the open case |

| | |
|---|---|
| ![About This Macintosh: PowerBook 100, System 7.1, 8 MB](docs/images/mac_about.png) | ![Windows 3.1 Program Manager](docs/images/pc_program_manager.png) |
| The Mac: System 7.1 on 800 x 600 | The PC: Windows 3.1 on 800 x 600 |

## Hardware at a glance

| | |
|---|---|
| Processor | RP2350B, two Cortex-M33 cores at 300 MHz (core voltage 1.20 V), 16 MB flash, 16 MB PSRAM |
| Display | Sharp LS060S2UD01 Memory LCD, 800 x 600, 8-bit parallel bus |
| Keyboard | Solder Party KeebDeck keypad, scanned by an STM32F042 running QMK |
| Trackpad | Azoteq TPS48-P203-S module over I2C, on a hinged carrier that clicks |
| Wireless | ESP32-C3: Wi-Fi as a PPP modem, Bluetooth LE mouse |
| Storage | microSD card, disk images as files. Wired for 4 bits; the firmware uses 1-bit SPI |
| Sound | TLV320AIC3100 codec, two speakers, 3.5 mm headset jack |
| USB | three USB-C ports; a CH334F hub serves them when the notebook is the host |
| Power | two Nokia BL-5C cells, each with its own BQ24040 charger, TPS631000 for 3.3 V |
| Other | RV-3028 clock, lid sensor, two Qwiic sockets, one debug connector for all three processors |

![Block diagram of the notebook](docs/images/system_diagram.png)

The diagram shows how the board is wired. Its 4-bit link to the microSD card is not used by the firmware yet: [pin map](docs/pinmap.md#sd-card-what-the-board-can-do-and-what-the-firmware-does).

More diagrams and the flow charts of the firmware: [docs/architecture.md](docs/architecture.md).

## What is in here

| Folder | Contents |
|---|---|
| [hardware/](hardware/README.md) | KiCad projects and fabrication files of the four boards: mainboard, battery contact board, display adapter, trackpad click board |
| [case/](case/README.md) | 3D-printed case: STEP, STL and ready-made 3MF print projects, and the list of screws |
| [firmware/](firmware/README.md) | Mac emulator, PC emulator, boot picker, Wi-Fi modem, keyboard keymap |
| [tools/](tools) | the repository's own consistency check |
| [docs/](docs) | [how it works](docs/architecture.md), [assembly](docs/assembly.md), [first power-on and programming](docs/bringup.md), [what was tested](docs/verification.md), [pin map](docs/pinmap.md), [debug connector and Qwiic](docs/debug_connector.md) |

## What you have to bring

No Apple or Microsoft software is included, so there is no ready-to-flash image. To build the Mac you need your own PowerBook 100 ROM
file and a System 7.1 disk image; to build the PC you need the installation disks of MS-DOS 6.22, and of Windows 3.1 if you want it. [firmware/README.md](firmware/README.md)
says which files and where they go.

## Status

The notebook works: both machines, display, keyboard, trackpad, sound, SD card, Wi-Fi and Bluetooth mouse.
The case files are the printed versions. The mainboard file is newer than the boards that were made (fabrication files of 2026-12-04): one trace has
changed since then, and it leaves one design-rule error. See [hardware/README.md](hardware/README.md#known-issue).

This is a personal project, shared as it is. It charges lithium-ion cells: check the power circuit yourself before you build it.

## Thanks

- [pico-mac](https://github.com/evansm7/pico-mac) and [umac](https://github.com/evansm7/umac) by Matt Evans, and
  [Musashi](https://github.com/kstenerud/Musashi) by Karl Stenerud: the base of the Mac side
- [tiny386](https://github.com/hchunhui/tiny386) by He Chunhui: CPU interface of the PC side, and the reference it was checked against
- [KeebDeck](https://www.solder.party/docs/keebdeck/keyboard/) by Solder Party: the keypad and its open hardware design
- [no-OS-FatFS-SD-SPI-RPi-Pico](https://github.com/carlk3/no-OS-FatFS-SD-SPI-RPi-Pico) by Carl Kugler, [FatFs](http://elm-chan.org/fsw/ff/) by
  ChaN, [TinyUSB](https://github.com/hathach/tinyusb) and [QMK](https://github.com/qmk/qmk_firmware)

## Licence

Different parts have different licences: see [LICENSE.md](LICENSE.md).
