# Licences

Copyright (c) 2026 Will Whang for the work made for this project.

| Part | Licence | Why |
|---|---|---|
| `case/`, `docs/`, `tools/`, the pages in `firmware/`, `hardware/battery_contact`, `hardware/display_adapter`, `hardware/click_switch` | [MIT](docs/licenses/MIT.txt) | own work |
| `hardware/mainboard` | [CERN Open Hardware Licence v1.2](docs/licenses/CERN-OHL-1.2.txt) | uses the keyboard circuit of Solder Party's KeebDeck Basic and the footprint and models of the KeebDeck keypad, which both have this licence |
| `firmware/x86`, `firmware/wifi_modem` | [MIT](docs/licenses/MIT.txt), except the files below | own work |
| `firmware/pico-mac` as a whole, and any firmware built from it | [GPL version 2](docs/licenses/GPL-2.0.txt) | umac contains GPLv2 code; the new files in it are MIT |
| `firmware/keyboard` (the keymap source) | GPL version 2 or later | a changed copy of Solder Party's QMK keymap, which has this licence |
| the keyboard binary in `firmware/pico-mac/include/kbd_fw.h` | [GPL version 3](docs/licenses/GPL-3.0.txt) | a QMK build for an STM32. QMK's files are GPL version 2 or later, a few version 3 or later. The build links the ChibiOS/RT kernel, which is GPL version 3 only, and ChibiOS HAL and ARM CMSIS files under [Apache 2.0](docs/licenses/Apache-2.0.txt). QMK's documentation says that binaries for ARM processors must be shipped under GPL version 3 |

Code by others keeps its own terms, which are in the files or beside them:

| Code | Author | Licence |
|---|---|---|
| pico-mac, umac | Matt Evans | MIT; umac's `disc.c`, `b2_macos_util.h` and `sonydrv.S` (Basilisk II, Christian Bauer) and its keymaps (Mini vMac) are GPLv2 |
| Musashi (`firmware/pico-mac/external/umac/external/Musashi`) | Karl Stenerud | MIT. Its softfloat folder is John R. Hauser's SoftFloat 2b as repackaged by MAME (terms in the `README.txt` there); `m68kmmu.h` carries a notice of the MAME team |
| no-OS-FatFS-SD-SPI-RPi-Pico (also in `firmware/x86/board/sd`) | Carl John Kugler III, with parts by Neil Thiessen and ARM | [Apache 2.0](docs/licenses/Apache-2.0.txt). Its `demo_logging.c`, not used here, has the FreeRTOS header (GPL version 2 with an exception) |
| FatFs | ChaN | FatFs licence (BSD style) |
| `firmware/x86/include/i386.h` | He Chunhui (tiny386) | BSD 3-clause, `LICENSE-tiny386` |
| TinyUSB parts in `firmware/pico-mac/include/tusb_config.h` and `src/hid.c` | Ha Thach | MIT |
| `pico_sdk_import.cmake` (two copies) | Raspberry Pi | BSD 3-clause |

KiCad symbols, footprints and 3D models from the KiCad libraries are CC-BY-SA 4.0 with KiCad's design exception.

The screenshots in `docs/images` show Apple and Microsoft software. What they show stays their owners'.

Product names belong to their owners. This project has no connection with Apple, Microsoft or the makers of the parts.

The sources of the KeebDeck designs: <https://github.com/solderparty/keebdeck_basic_hw> and <https://github.com/solderparty/keebdeck_keyboard_hw>. The source of the QMK keyboard binary: `firmware/keyboard/qmk_vnb_keymap`, placed as `keyboards/solderparty/keebdeck_basic/keymaps/vnb` in
<https://github.com/solderparty/qmk_firmware>, branch `keebdeck_basic`, commit `4e97ff875369fd8da2dc89d0795b827800ea8204`, with its submodules
(ChibiOS 21.11.3 from <https://github.com/qmk/ChibiOS> at `8bd61b80`). The build command is in [firmware/README.md](firmware/README.md#keyboard).
The keyboard chip takes new firmware through its ROM boot loader: [docs/bringup.md](docs/bringup.md#keyboard-chip-stm32f042).

The keyboard binary is carried inside the Mac firmware as data for the keyboard chip. The RP2350 program does not run it and is not linked with it.
