# x86/board/chooser: Mac or PC at power-on

A small program at the end of the flash. It shows a menu at every power-on and starts the Mac firmware or the PC firmware, which both lie in the same 16 MB.

## Install

Build the three ELF files and `dual.bin` as [firmware/README.md](../../../README.md#both-in-one-flash) says and program `dual.bin` at 10000000.
`dual.sh <folder> <what>` does the programming with OpenOCD on a Linux computer with the debug probe; `<folder>` is the one `dual.py make` wrote.
Shut the Mac down first: programming is a hard reset.

| `dual.sh <folder> ...` | Writes | When |
|---|---|---|
| `all` | `dual.bin`, the whole flash, 4 to 5 minutes | first time, and after a Mac build that moved the PC's place |
| `pc` | the PC at its place (`pc.at`) | another PC build; run `dual.py make` first |
| `mac` | the Mac around the PC, and the chooser's sector | another Mac build whose `pc.at` is the same |
| `chooser` | the chooser and `vector.bin` | another chooser. The first sector holds the reset vector at the chooser's entry, which moves with every build. With the old vector the notebook does not start at all |
| `mac_back` | the Mac's own first sector, seconds | **recovery**: the chooser is out of the way and the notebook starts the Mac |
| `solo`, `solo_back` | the chooser in front of a PC-only flash, and away again | to try the chooser in seconds (`dual.py solo`) |

**Do not flash a PC-only `.bin` at 10000000 over the combined image:** it lands on the Mac and looks for its disks in the wrong place.
A Mac flashed the ordinary way puts everything back to a Mac alone; then `all` again.

The PC's place begins at the first 4 KB boundary in the free part of the Mac's start-up disk. A Mac build that grows past that boundary moves the place up
a sector; `dual.py make` then writes another `pc.at`, and `all` is needed. If the PC no longer fits, `make` stops and nothing is flashed.

## Use

**The menu comes at every power-on and waits for the choice:** a grey screen with a picture of each machine, a small one-piece Macintosh and a desktop PC
with its monitor, "Macintosh" and "Windows" under them and an arrow under the chosen one, at first the Macintosh. No other words.

- Left / Right (or Up / Down, Tab, Space) move the arrow, Return starts. M, P, 1, 2 start one at once.
- M or P held while switching on starts that machine without the menu.
- **Five seconds without a key: the Macintosh.** Once a key was pressed the menu waits a minute, then starts the one chosen.
- A running machine that asks for the other one (`dual_restart`) gets it without the menu.
- **Not Esc:** held at power-on it sends the keyboard's own chip into its boot loader.

`mkart.py` draws the two pictures (one for each selection) and packs them into `art.h` (7.5 KB each). `chooser.c` only unpacks, so `mkart.py <folder>`
writes PNGs that are dot for dot what the panel shows.

## Layout of the 16 MB

The sizes are those of the author's build of 2026-12-26 from this repository (PowerBook 100 ROM, a 15 MB start-up disk, the PC with an MS-DOS-only 24 MB
disk). `dual.py make` works the places out at every build.

| Flash offset | | Bytes |
|---|---|---|
| 000000 - FBFD60 | the Mac as its ELF has it, but for the 4 bytes at 000004 (reset vector -> chooser) | 16,514,400 |
| 4C4000 - F33000 | in it: the free blocks of its start-up disk, all zero in the ELF. **The PC with floppy and hard disk** | 10,940,416, used 7,724,032 |
| FE0000 | the chooser | 41,420 of 122,880 |
| FFE000 | `struct dual_info`: the Mac's reset handler, the PC's place | 4,096 |
| FFF000 | a log of the choices, 1,024 words | 4,096 |

- **Build the PC with `DISK_AT=0x10067000`** (`build.py pc`): the default 10100000 leaves a gap of 0.6 MB between program and disks. `dual.py` finds the free
  stretch, checks the size and stops if the PC does not fit. A disk with Windows on it does not fit (14 MB): Windows goes on the SD card
  ([../../../DEVELOPMENT.md](../../../DEVELOPMENT.md#windows-on-the-notebook)).
- **The Mac never writes to its flash disk.** `disc_setup()` in `firmware/pico-mac/src/main.c` gives drive 0 `disc_overlay_read` / `_write`
  (`src/disc_overlay.c` there): a written sector goes to the PSRAM above the Mac's memory and is gone at the next start. The ELF has no flash-writing
  function of the SDK at all. So a file the user copies onto "PowerBook HD" may be given the blocks where the PC lies: it is read back from the PSRAM, the
  PC is not touched, and the file is gone at the next start, as before.
- **Checked by `dual.py make` on every Mac ELF:** no flash-writing SDK function; free blocks by the volume's own bitmap, all zero; nothing in the boot ROM's
  block loop but an image type (no hash, no signature, so the ROM has nothing to compare the changed vector with); only the word at 000004 changes. It
  prints the first 16 digits of the ELF's SHA-256.

## How a machine is started

1. The boot ROM takes stack and reset vector from the first sector and comes to `chooser_entry()`.
2. No request in the watchdog's scratch registers 2 and 3: ordinary SDK start, keyboard over I2C. M or P held: that machine. Else the menu. The choice is
   written as a request and the chip is reset through the **watchdog**.
3. With a request `chooser_entry()` uses registers and stack only and jumps: the chip is as after any reset (the watchdog resets all but oscillators,
   POWMAN and its own scratch registers). PLLs, PSRAM, core 1, interrupts, panel pins: nothing of the chooser is left. Neither firmware needed a change for that.
4. The Mac runs where it is linked. The PC is linked for 10000000 as always: QMI address translation (`ATRANS0..2`) moves its place there, then the XIP
   cache is emptied. `ATRANS3` (10C00000 on) stays: the chooser runs there. Not used: `rom_chain_image()` and partition tables; the ROM's documentation in
   the SDK does not say what translation it leaves, and this needs neither picotool nor a second IMAGE_DEF.

- **A translated PC must not write to flash with the SDK's functions:** they take physical offsets and would hit the Mac.
- The menu lights the panel as `pcboot.c` does and ends with the driver's `video_standby()` (STBY, 70 ms, RESET, supply off) and 100 ms; the chosen
  firmware then powers it up anew. Its `lcd_init_panel()` begins with RESET low and supply off in any case. The slide switch is watched while the menu is lit.
- Every choice is written to the log at FFF000. Nothing reads the log for a decision.

## Restart into the other machine (the hook; neither firmware has it yet)

`dual.h`, on core 0: `video_standby(); dual_restart(REQ_KEEP | M_MAC);` (`M_PC`; or `REQ_MENU` for the menu), with `#define DUAL_RESTART` before the
include. The Mac must have put its card disks away first (Special > Restart does; the hook belongs where the firmware sees the Mac shut down). Without
the chooser in flash it is an ordinary restart.

## Tools

- `dual.py build`: `<B>/chooser/chooser.elf` and `chooser.nm`. `dual.py make`, `dual.py solo`: the files for `dual.sh`.
- `ch.py`, on the computer with the debug probe: `stat` what the chooser did and which machine is mapped; `into mac|pc|menu [keep]` the hook from the
  probe; `key`, `shot` in the menu (these two need `chooser.nm` beside `ch.py`).

## Tried on the author's notebook (December 2026)

| | |
|---|---|
| combined image, program + verify | 4 min 11 s |
| the PC from its place at 4C4000 | Windows 3.1 up, panel 30.9 pictures a second, keyboard and trackpad chips answer; 56.0 M instructions 14.2 s after its start (55.5 M at 14.0 s when it lies at offset 0: no difference) |
| the Mac through the chooser | first instructions 2.4 s after the reset, Finder with both card disks, no faults |
| a request from either machine, from the probe | starts the machine asked for |
| menu, by request and with keys from the probe | drawn, selection moves, panel off, chosen PC lights it again (30.7 a second) |
| menu at a real power-on, chosen with the keyboard | starts the machine chosen |
| time the chooser adds | 0.15 s for the key look (0.7 s at most if the keyboard does not answer), then the menu: 5 s if nobody presses a key; plus one more reset |

**Not tried:** M or P held at a real power-on; the slide switch while the menu is lit; hours of use.
