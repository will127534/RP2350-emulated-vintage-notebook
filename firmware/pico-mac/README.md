# pico-mac: the Mac side of the notebook

A PowerBook 100 emulator for the RP2350B. It started as Matt Evans' [pico-mac](https://github.com/evansm7/pico-mac) and [umac](https://github.com/evansm7/umac)
(Mac 128K on a Raspberry Pi Pico) and has been changed a lot. **Build it as [../README.md](../README.md#mac) says**, not with the upstream instructions.

| Folder or file | What it is |
|---|---|
| `src/main.c` | start-up, both cores' main loops, disks |
| `src/video_ls060.c`, `src/lcd_ls060.pio` | the Sharp panel |
| `src/audio.c`, `src/i2s_audio.pio` | sound to the codec |
| `src/sd_hw_config.c` | the SD card (SPI) |
| `src/kbd_dfu.c`, `include/kbd_fw.h` | loads the keyboard chip's firmware over USB |
| `include/hw.h` | pins |
| `external/umac/` | the emulator with the PowerBook 100 hardware; `external/umac/external/Musashi` is the 68000 |
| `external/no-OS-FatFS-SD-SPI-RPi-Pico/` | SD card and FAT |
| `tools/` | makes the ROM and disk headers (`mk_pb100_incbin.py`, `make_blank_hfs.py`) and holds the Mac programs: `tools/mac_app/notebook_app.S` (settings: key light, Wi-Fi, Bluetooth mouse) and `tools/mac_app/chat/` (a chat program). Most other scripts need files that are not here: [../DEVELOPMENT.md](../DEVELOPMENT.md) |
| `sim/` | an older check: the Mac Plus version of the firmware on a PC, wired from the KiCad netlists. It does not build with the present sources: [README](sim/README.md) |

The CMake option `UMAC_PB100=ON` selects the PowerBook 100. Without it the older Mac Plus version is built, which the notebook no longer uses; several scripts
in `tools/` (System 7 image for the Plus, `e2e_test.py`, the Bad Apple images) belong to that version.

`boards/emulate_mac_rp2350b.h` is the author's earlier test board ("the eval board" in comments). It is the default when `PICO_BOARD` is not given.

`tools/mac_app/notebook_app.bin` is `notebook_app.S` assembled (2,834 bytes); the commands are at the top of `tools/build_notebook_app.py`.

The original project's README: [README_UPSTREAM.md](README_UPSTREAM.md).
