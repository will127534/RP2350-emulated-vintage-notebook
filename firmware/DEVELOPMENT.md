# Test tools and what they need

Building the firmware needs none of this: see [README.md](README.md). This page is for the many test scripts in these folders. They were written for one
setup, the author's, and are published as they are. Some run anywhere after the steps below. Others have that setup's folders in them and need editing.

Two computers appear in the scripts:

- **A Linux computer**, where the emulators are built and run as ordinary programs. The author's is a Raspberry Pi 5 (64-bit, Debian's GCC 14.2), and
  comments call it "the Pi". Scripts that copy files to it over ssh take its address from `PI` (default `pi@raspberrypi.local`) and work in `~/vnb/x86/...` there.
- **The computer with the Arm compiler** (arm-none-eabi-gcc 10.3), which builds Cortex-M33 code. Scripts take the compiler's folder from `ARM_GCC_BIN`.

Python packages, as far as a script uses them: `pillow`, `numpy`, `capstone`, `mpmath`, `matplotlib`, `pyserial`, and for the Mac disk tools
`pip install -r pico-mac/tools/requirements.txt`.

## What the PC-side tests need

These are not in this repository and go into `firmware/x86`:

| What | Where it goes | From |
|---|---|---|
| tiny386, the reference emulator (BSD-3) | `x86/tiny386/` | <https://github.com/hchunhui/tiny386>, commit `10003c36b948662e5851cff5ca448aaeea78c207` |
| SeaBIOS (LGPL-3), build `rel-1.17.0-7-g106549a4-dirty` (1.17.0 with changes) | `x86/bios.bin`, 131,072 bytes | file `386/bios.bin` of <https://github.com/rh1tech/frank-386>, commit `48c99bb7f02db99fd2bfd0809863db84d4ada95d` |
| its VGA BIOS | `x86/vgabios.bin`, 39,424 bytes | file `386/vgabios.bin` of the same commit |
| Windows 3.1 as an ISO image, yours | `x86/img/win31.iso` | `windrv/make_vnbmono.py` accepts one VGAMONO.DRV only: 45,024 bytes unpacked, MD5 `32458998291f8cf36bcf10e8251bb0bb` |
| MS-DOS 6.22 installation disks, yours | any folder with `Disk1.img`, `Disk2.img`, `Disk3.img` | |

```sh
cd firmware/x86
git clone https://github.com/hchunhui/tiny386 && git -C tiny386 checkout 10003c36b948662e5851cff5ca448aaeea78c207
git clone https://github.com/rh1tech/frank-386 /tmp/frank-386 && git -C /tmp/frank-386 checkout 48c99bb7f02db99fd2bfd0809863db84d4ada95d
cp /tmp/frank-386/386/bios.bin /tmp/frank-386/386/vgabios.bin .
sha256sum bios.bin vgabios.bin
```

```
54999d10d5460ac5c8df105ab73d812e80841245a629f510a72feec9623cb8d2  bios.bin
484e5b70263312379ee4b7d078741f0de6d93e762759ca1e4407b9dea08fedd2  vgabios.bin
```

tiny386's own `seabios` folder holds only a configuration and a patch, no binary. The firmware for the notebook needs `vgabios.bin` only; `bios.bin` is for the reference emulator.

The folders then look like this (`*` = you add it; all of them are in `.gitignore`):

```
firmware/x86/
  tiny386/        *
  bios.bin        *
  vgabios.bin     *
  img/win31.iso   *
  ref/            reference PC: build.sh makes refbench2; win31files/ and the hd_*.img appear here
  windrv/         display, sound and power drivers into an installed image; out/ appears here
  pc/             our PC around tiny386's CPU or ours: build.sh makes pcbench
  msdos/          the whole PC with our CPU, VGA and sound: build.sh makes pcdos
  tests/ cosim/   instruction tests and the step-by-step comparison
```

## Windows 3.1 on the reference PC, from nothing

```sh
cd firmware/x86/ref
./build.sh                                          # refbench2
python3 make_msdos.py <your disks> hd_dos.img 64    # MS-DOS 6.22 on a 64 MB disk
./make_win31.sh vgamono hd_win31_mono.img           # Windows SETUP with an answers file, about 30 s
cd ../windrv
./make_image.sh                                     # the 800 x 600 driver: hd_win31_mono800.img
./run.sh hd_win31_mono800.ini; ../ref/rx.py -p 7098 "until C:" "=WIN /3" "settle 2500 25000" "shot shots/a.ppm"; ./stop.sh
```

More in [x86/ref/README.md](x86/ref/README.md). `windrv/sound.py`, `adlib.py` and `apm.py` add Windows' own Sound Blaster, AdLib and power drivers to
such an image in the same way.

## Windows on the notebook

A disk with Windows on it does not fit into the flash beside the Mac. The free part of the Mac's start-up disk is 10.9 MB; program and floppy take 2 MB of
it, which leaves about 9 MB for the hard disk's used sectors. MS-DOS 6.22 alone needs 5.7 MB; a 24 MB disk with Windows 3.1 needs 14.2 MB. So the flash
holds MS-DOS only, and **Windows goes on the SD card** as the file `PC/WIN31.HDD`:

- any disk image whose size is a multiple of 512 bytes and under 2 GB, with a boot sector (55 AA at its end), not read-only;
- for example `hd_win31_mono800.img` from the steps above, copied to the card (FAT32 or exFAT) under that name.

With a card that has no such file, the PC makes one at its first start from the disk in flash (the card needs 80 MB free). After power-on the PC types
`win /3` at the first prompt; press a key before that to stay in DOS.

Copying `hd_win31_mono800.img` to a card was not tried on the notebook. The disk on the author's notebook was made the same way, as an image installed on
a computer and put on the card.

## What was run from a clean copy

On 2026-12-26 fresh copies of this repository with the files above were tried, on the Pi unless a line says otherwise:

| Step | Result |
|---|---|
| `ref/build.sh`, `pc/build.sh`, `msdos/build.sh`, `pc/sndtest/build.sh`, `pc/comtest/build.sh`, `pc/opltest/build.sh`, `pc/apmtest/build.sh on`, `vga/test/build.sh` | all build |
| `ref/make_msdos.py` (hard disk and floppy), `ref/make_win31.sh vga` and `vgamono`, `fat16.py clone`, `windrv/make_image.sh` | disks made; Windows starts in enhanced mode at 800 x 600 with the changed driver |
| `tests/build.sh gen ref cpu orig fast`, `tests/gen.sh`, `build/run_ref`, `tests/findings.sh` | 19 groups, 1,274,890 vectors; the reference replays all; our core: 0 failed ([FINDINGS.md](x86/tests/FINDINGS.md)) |
| `cosim/build.sh ../cpu/vnb386.c`, `cosim/run.sh 3e7`, `cosim/fuzz.sh 1 2 pm32` | no difference in 30 million vt of the MS-DOS 6.22 floppy; both random runs equal |
| in `x86/cpu/`: `co.sh 2e7`, `traptest`, `record.sh` and `replay`, `fuzz.sh` | run. `fuzz.sh`: seeds 1 to 16 with 3,000 tests and 101 to 104 with 30,000: no difference |
| `pc/opltest/oplt` | 34 tests, 0 BAD (Linux with glibc) |
| `asmcheck/build.sh ../cpu <folder> -DVNB386_ASM=1`, on Windows with the Arm compiler | all programs build; not run |
| the firmware from a clean copy with the real ROM and disks, as [README.md](README.md) says, on Windows | flashed to the author's notebook and tried there: [docs/verification.md](../docs/verification.md#this-repository-on-the-authors-notebook) |

Everything else on this page was **not** run from a clean copy.

## Scripts that need more

Paths in the first column are under `firmware/`.

| Scripts | What they expect |
|---|---|
| in `x86/board/`: `pc.py`, `run.py`, `reset.sh`, `flash.sh`, `ch.py` and `dual.sh` (chooser), `sdxfer.py`, `keep.sh`, `burst.py`, `typ.py` (sd), the Python files of audio and net; `pico-mac/tools/pico_bridge.py`, `guest_crash_watch.py`, `audio_deep_qc.py`, `qc_lcd_1bpp.py`, `replay_board_input.py`, `stress_cold_reset.py`, `verify_video.py` | a notebook on a CMSIS-DAP debug probe and an OpenOCD with `target/rp2350.cfg` on `PATH`. The x86 ones read memory through `x86/board/ap.cfg` without halting the cores and need the `.nm` file of the flashed build beside `pc.py` (`build.py` writes it). `pico_bridge.py` takes its serial port from `PICO_BRIDGE_PORT`. `boardtest.sh` (audio) and `keep.sh` also want the author's folders under `~/vnb/x86` and a lock script that is not included |
| `wifi_modem/bench/*.tcl`, `chime/*.tcl`, `sdput.py`, `kbload.sh` | a notebook on a debug probe, OpenOCD and `ap.cfg`. Most hold RAM addresses of one firmware build and several write to them: replace every `0x2...` address with the one from your own build (`nm firmware.elf`) first |
| `x86/board/sd/test/run.sh`, and the test folders of usb, panel and net (setup) beside it | no notebook, but disk images, VGA state files and a built `NOTEBOOK.EXE` that are not included |
| `x86/board/build.py all`, `run.py`, `mods.sh` | two recorded Windows sessions packed by `pack.c`, not included |
| `sync.sh`, `push.sh`, `pi.sh`, `sh.sh`, `from_pc.sh`, `getshots.sh`, `getpics.sh`, `x86/cpu/pics.sh`, `wifi_modem/idf/flash_from_pi.sh` | copy files to the computer in `PI` and run them there in `~/vnb/...`. Change the folder, or run the scripts on the Linux computer itself |
| `x86/cpu/m33*.sh`, `x86/asmcheck/`, `x86/tests/fpu/m33.sh`, `x86/vga/test/greycost.sh`, `x86/pc/opltest/m33cost.sh` | arm-none-eabi-gcc 10.3 (`ARM_GCC_BIN`), and a 64-bit Arm Linux computer that runs 32-bit programs, reached as `PI`. `asmcheck` also needs there: recordings made by `record.sh`, the vectors made by `gen.sh`, and the build folder that `co.sh` makes |
| `x86/cpu/co.sh`, `fuzz.sh`, `record.sh`, `speed.sh` | `co.sh` first: it makes a folder `co` beside itself. `speed.sh` also needs tiny386's fast variant built there (several minutes) |
| `x86/ref/onebit.py`, `sheet.py`, `x86/vga/test/cmpref.py` | PNG pictures in `x86/ref/shots/`. `ref/tour.sh` writes them as `.ppm`; `getshots.sh` fetches and converts them. On one computer convert them yourself |
| `x86/ref/figures.sh`, `slow.sh`, `tour.sh`, `scheme.sh`, `bigfonts.sh`; `x86/windrv/tour.sh`, `draw.sh`, `count.sh`, `own.sh`, `works.py` | the images of [x86/ref/README.md](x86/ref/README.md). They were written with an earlier DOS and not all run again with MS-DOS 6.22. `works.py` needs the Microsoft Works 3.0 disks |
| `x86/vga/test/*.sh` and `*.py` but `build.sh` | recordings (`*.vlog`), `boot.ini` and Windows images named in each script; none is included, and `win.sh` looks for them in a folder `win` beside `test` |
| `x86/pc/regress.sh`, `x86/vga/test/regresspc.sh` | the test disks listed at the top of `regress.sh`; one is Windows installed by hand |
| `x86/pc/sndtest/`, `x86/pc/opltest/` (all but `build.sh` and `oplt`) | a Windows image with the sound drivers (`windrv/sound.py`, `adlib.py`), given as an argument |
| `x86/pc/comtest/*.sh`, `x86/pc/apmtest/*.py` | DOS and Windows images with the test programs on them; `net.py`, `dial.py` also LSPPP and mTCP's HTGET |
| `x86/tests/fpu/`, `x86/tests/build_realcpu.bat` | Windows on an x86 processor with the Visual Studio 2019 build tools (32-bit) for the true results; the Linux computer in `PI` for our side; `mpmath` for `truth.py` |
| `x86/setupapp/NOTEBOOK.C` | a 16-bit Microsoft C compiler for DOS |
| `wifi_modem/bench/` (the rest), `pico-mac/tools/mac_app/chat/run_*.sh` | the Mac emulator built for Linux, a PowerBook 100 ROM and disk in `~/vnb`, and for some a second ESP32. `macbench.c` is the older Mac Plus (`build.sh`, umac's sources copied into a folder `umac` beside it); the PowerBook one is `pbbench.c` with `pb_build.sh` |
| `pico-mac/tools/build_notebook_app.py`, `build_hello_window_app.py`, `build_bad_apple_app.py`, and through them `build_pb100_disk.py`, `build_bad_apple_images.py` | `bad_apple_shell_donor.rsrc` in a folder `assets` under `firmware`, not included; m68k-linux-gnu binutils |
| `pico-mac/tools/build_pb100_disk.py`, `build_apps_sd_image.py` | the author's disk images in the same `assets` folder, not included |
| `pico-mac/tools/mac_app/chat/build.sh` | m68k-linux-gnu-gcc |
| `pico-mac/sim/` | not kept up since 2026-12-03: it builds the older Mac Plus version and does not compile with the present sources (tried 2026-12-26). Windows, MSYS2 UCRT64 GCC, kicad-cli, CMake, Ninja, the Pico SDK; paths from `UCRT64_BIN`, `KICAD_CLI`, `CMAKE`, `NINJA`, `PICO_SDK_PATH`, `PIOASM`. The three tests in `sim/tests` run on their own, and `pico-mac/sim/tools/gen_wiring.py` still works on the published schematics (48 GPIOs, 13 checks, 0 failed on 2026-12-26) |
| `pico-mac/tools/e2e_test.py`, `build_system7_image.py`, `build_bad_apple_*.py`, `relocate_rom_refs.py`, `mkrom.c`, `set-disc-image.sh`, `generate_alert_compat_header.py`, `build_multifinder_image.py`, `wifi_modem/build_network_disk.py`, `patch_serial.py` | the older Mac Plus version of the firmware and its System disks |

The READMEs in the x86 test folders name recordings, disk images and result files that stayed on the test computer.
