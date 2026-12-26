# vnb386: a 386 PC on the RP2350

An emulator of a 386 PC, written for this notebook. Core 1 of the RP2350 runs the CPU, the PC's devices, the BIOS and the SD card. Core 0 does the rest:
the picture, keyboard, trackpad, sound output, USB, the link to the modem and the battery.

| Folder | What it is |
|---|---|
| `cpu/` | the 386 core in C, its fast path in Thumb-2 assembly (`fast.S`) and the 387 (`fpu387.inc`): [README](cpu/README.md) |
| `pc/` | the machine around it: BIOS, interrupt controller, timer, keyboard controller with PS/2 mouse, clock, PC speaker, serial port (16550A), Sound Blaster (DSP 2.00, 8 bits mono), AdLib, power management (APM 1.1); `pcbench`, the same machine as a Linux program |
| `vga/` | VGA, and the way from its picture to the panel: [README](vga/README.md) |
| `board/` | the firmware for the notebook: start-up (`pcboot.c`), panel, input, sound, SD card, USB, Wi-Fi modem, battery |
| `board/chooser/` | the menu at power-on, Mac or PC: [README](board/chooser/README.md) |
| `windrv/` | `make_vnbmono.py` changes your own copy of Windows 3.1's VGAMONO.DRV to 800 x 600. `install.py`, `sound.py`, `adlib.py`, `apm.py` put it and Windows' own Sound Blaster, AdLib and power drivers into a disk image |
| `setupapp/` | `NOTEBOOK.C`, a text-mode DOS program for the Wi-Fi network and the Bluetooth mouse. It also runs in a DOS box of Windows. Needs a 16-bit Microsoft C compiler (small model). No build script and no binary are included |
| `include/` | the CPU interface, `i386.h` from tiny386 |
| `msdos/` | the whole PC as a Linux program (`pcdos`) with a Python driver, for tests |
| `tests/`, `cosim/`, `asmcheck/`, `ref/` | the checks: recorded instructions, runs in step with tiny386, the assembly against the C code, the reference system |

It runs MS-DOS 6.22 and Windows 3.1 in standard and enhanced mode.

Not done: debug-register breakpoints, `RDTSC`, NMI. The firmware build checks no segment limits and no segment types or privilege levels beyond what
tiny386 checks; the C core has them behind `VNB386_STRICT=1`, which cannot be combined with the assembly loop. The machine has no disk controllers (disks
through the BIOS only), no A20 gate and no parallel port.

How to build it: [../README.md](../README.md#pc).

| | |
|---|---|
| ![Windows 3.1 Program Manager, 800 x 600 in black and white](../../docs/images/pc_program_manager.png) | ![Solitaire in Windows 3.1](../../docs/images/pc_solitaire.png) |
| Windows 3.1 at the panel's 800 x 600, with the changed monochrome driver | Solitaire, as the emulator draws it before the picture is turned into black and white |

![MS-DOS 6.22: the output of mem](../../docs/images/pc_msdos_mem.png)

`cpu`, `vga`, `ref`, `tests`, `cosim`, `asmcheck` and `board/chooser` have a README each. They name test images and recordings that are not in this repository.
What the test scripts need, tiny386 and the BIOS files included: [../DEVELOPMENT.md](../DEVELOPMENT.md).
