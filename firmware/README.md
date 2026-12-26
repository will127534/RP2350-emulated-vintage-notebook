# Firmware

| Folder | Runs on | What it is |
|---|---|---|
| `pico-mac/` | RP2350B | PowerBook 100 emulator: [pico-mac](https://github.com/evansm7/pico-mac) and umac with the notebook's display, sound, keyboard, trackpad, SD card, battery, clock and sleep |
| `x86/` | RP2350B | PC emulator `vnb386`: 386 and 387, VGA, Sound Blaster, AdLib, serial port. Overview: [x86/README.md](x86/README.md) |
| `x86/board/chooser/` | RP2350B | picks Mac or PC at power-on: [its README](x86/board/chooser/README.md) |
| `wifi_modem/` | ESP32-C3 | a modem that answers PPP and passes it on to Wi-Fi, plus the Bluetooth mouse: [its README](wifi_modem/README.md) |
| `keyboard/` | STM32F042 | QMK keymap |

Many scripts in these folders are the author's own test tools. What they need, and which of them run from a fresh copy: [DEVELOPMENT.md](DEVELOPMENT.md).
Building the firmware does not need them.

How the parts work together, as diagrams: [../docs/architecture.md](../docs/architecture.md).

## What you need

Made with these versions on Windows; others may work. The commands below are for a POSIX shell: on Windows use Git Bash.

- Raspberry Pi Pico SDK 2.3.0, Arm GNU toolchain 10.3, CMake, Ninja, Python 3
- a C++ compiler for your own computer: the Pico SDK builds its `pioasm` with it. A ready-made `pioasm` does instead: `-Dpioasm_DIR=...` for the Mac,
  `PIOASM_DIR` for the PC
- for the Mac also `make`, and `pip install -r pico-mac/tools/requirements.txt`
- for the modem ESP-IDF 5.5.7

Both emulators run the RP2350 at 300 MHz with the core at 1.20 V. At the chip's usual 1.10 V the first board crashed within seconds.

**Not in this repository**, because it belongs to others:

| For | File |
|---|---|
| Mac | PowerBook 100 ROM, 256 KB, checksum `96645F9C` |
| Mac | a start-up disk image with System 7.1 for the PowerBook 100: a bare HFS volume, no partition map. The author's is 15 MB. For the flash with both machines its free space must be in one stretch big enough for the PC; `dual.py make` prints the sizes |
| PC | `vgabios.bin` of SeaBIOS: [where from](DEVELOPMENT.md) |
| PC | the three installation disks of MS-DOS 6.22 as 1.44 MB images |
| PC, optional | Windows 3.1, as an ISO image or a folder of its setup files |

## Mac

Run from the `firmware` folder:

```sh
python pico-mac/tools/mk_pb100_incbin.py --rom pb100.rom --disk pb100_boot.img
python pico-mac/tools/make_blank_hfs.py --out pico-mac/incbin/blank-hfs.h
cmake -G Ninja -S pico-mac -B build/mac -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_NO_PICOTOOL=1 \
      -DPICO_BOARD=vintage_notebook_rp2350b -DUMAC_PB100=ON
cmake --build build/mac
```

Make the folder `pico-mac/incbin` first. The result is `build/mac/firmware.elf`.

`pico-mac/external/umac/external/Musashi/m68kops.c` is normally made by a generator during the build. Here it is part of the source, because it has a change by hand (the short path for
A-line traps). Do not delete it.

More disks: put Mac disk images (`.img`, `.dsk`, `.hda` and others) into the top folder of a FAT32 or exFAT card. The first two by name appear on the desktop.
The start-up disk itself is in flash: what is written to it is lost at the next start.

`pico-mac/external/umac/include/alert_compat_data.h` is an empty stand-in for four alert sounds of the older Mac Plus version. The PowerBook 100 does not
need them: System 7.1 plays its alerts itself. Only the debug console's `alert` command would play them.

## PC

The disks are made from your own MS-DOS 6.22 installation disks: a folder with `Disk1.img`, `Disk2.img` and `Disk3.img`, here `msdos_disks`.
`vgabios.bin` and the disks go into the build folder:

```sh
export PICO_SDK_PATH=/path/to/pico-sdk B=$PWD/build/pc
mkdir -p $B && cp vgabios.bin $B/
python x86/ref/make_msdos.py msdos_disks floppy $B/fdd0.img
python x86/ref/make_msdos.py msdos_disks harddisk.img 24
python x86/board/mkhd.py harddisk.img $B
FPU=1 DISK_AT=0x10067000 COREFLAGS="-DVNB386_ASM=1 -DVNB386_ASM_ALIGN -DVNB386_BIG_COPY=__wrap_memmove" python x86/board/build.py pc
python x86/board/chooser/dual.py build
```

The results are `build/pc/fw/pcboot_ram.elf` and `build/pc/chooser/chooser.elf`. If the tools are not on `PATH`, set `ARM_GCC_BIN`, `CMAKE_BIN` and `NINJA_BIN` to
their folders; `PIOASM_DIR` takes a ready-made `pioasm`.

The flash holds this MS-DOS disk only. Drive C: is the file `PC/WIN31.HDD` on the SD card: any plain disk image with a boot sector, its size a multiple of
512 bytes and under 2 GB. If the card has no such file, the PC makes it from the disk in flash at the first start; it needs 80 MB free on the card.
Without a card the PC runs from the disk in flash, and what it writes is lost at power-off.

**Windows 3.1** goes on the card. A disk with Windows does not fit into the flash beside the Mac: a 24 MB disk with Windows needs 14.2 MB, about 9 MB are
free, and `dual.py make` stops. Install Windows into a disk image with the emulator on a computer ([x86/ref/README.md](x86/ref/README.md) and
[DEVELOPMENT.md](DEVELOPMENT.md)), then copy the image, for example `x86/windrv/hd_win31_mono800.img`, to the card as `PC/WIN31.HDD`.

After power-on the PC types `win /3` at the first prompt. Press any key before that to stay in DOS.

## Both in one flash

```sh
python x86/board/chooser/dual.py make build/mac/firmware.elf build/pc/fw/pcboot_ram.elf build/pc/chooser/chooser.elf build/dual
```

This writes `build/dual/dual.bin`, the whole 16 MB. The PC goes into the empty part of the Mac's start-up disk, so the script checks that there is room and stops if not.

## Putting it on the board

The RP2350 is programmed through pins 9 to 12 of the [debug connector](../docs/debug_connector.md) with any CMSIS-DAP probe and an OpenOCD that knows the RP2350:

```sh
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" \
  -c "init; cold_reset; program build/dual/dual.bin 0x10000000 verify; cold_reset; shutdown"
```

Use `cold_reset`, not a plain `reset`: [why, and the order for a new board](../docs/bringup.md#2-programming-order).

## Wi-Fi modem

```sh
cd wifi_modem/idf
idf.py -B build_notebook -D SDKCONFIG=build_notebook/sdkconfig build
```

On Windows `build.ps1` builds this and the test variant `build_bench`. It takes ESP-IDF from `IDF_PATH` and writes `build_notebook.log`. Flash it through pins 1 to 3 of the debug connector: [how](../docs/bringup.md#wi-fi-modem-esp32-c3). The Wi-Fi password is typed in on the notebook and stays in the
ESP32's own flash.

## Keyboard

Copy `keyboard/qmk_vnb_keymap` to `keyboards/solderparty/keebdeck_basic/keymaps/vnb` in Solder Party's
[QMK](https://github.com/solderparty/qmk_firmware) (commit `4e97ff87`), then:

```sh
make solderparty/keebdeck_basic:vnb SKIP_GIT=yes
```

The Mac firmware carries the built keyboard firmware in `pico-mac/include/kbd_fw.h` and loads it into a keyboard chip that is in its boot loader. After a
change, put the new `.build/solderparty_keebdeck_basic_vnb.bin` into that file with `xxd -i` and build the Mac firmware again.
