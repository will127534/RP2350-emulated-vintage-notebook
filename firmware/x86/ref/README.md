# ref: the reference system (DOS and Windows 3.1 on tiny386)

MS-DOS 6.22 and Windows 3.1 installed on tiny386, unchanged but for our socket front end (`refbench2.c`, port 7091). It shows what the software asks of a PC,
and it makes the disk images the other tests use.
**Needs** tiny386 in `../tiny386`, `../bios.bin`, `../vgabios.bin` and the Windows ISO as `../img/win31.iso`: versions and where to get them in
[../../DEVELOPMENT.md](../../DEVELOPMENT.md#what-the-pc-side-tests-need).
All images are installed here from the MS-DOS 6.22 disks and a Windows 3.1 ISO, which you bring.

**Result: Windows runs in standard mode and in 386 enhanced mode, in colour (VGA, 800 x 600) and in true black and white.**
Enhanced mode needs one line in SYSTEM.INI on this BIOS (below). Program Manager calls itself version 3.11.

## Images (made by the steps below; none is in this repository)

| Image | What |
|---|---|
| `hd_dos.img` | 64 MB, FAT16, MS-DOS 6.22, HIMEM.SYS, boots to `C:\>` |
| `hd_win31.img` | + Windows, VGA 640 x 480 in 16 colours. Install files in C:\WINSRC |
| `hd_win31_small.img` | the same in 24 MB, without C:\WINSRC |
| `hd_win31_bw.img` | `hd_win31` with the "Monochrome" colour scheme |
| `hd_win31_mono.img` | display "VGA with Monochrome display" |
| `hd_win31_mono_big.img` | + the larger 8514 fonts |
| `hd_win31_svga.img` | display "Super VGA 800x600 16 colors" |
| `hd_win31_svga_bw_big.img` | + "Monochrome" scheme + 8514 fonts |

`make_win31.sh` writes an `.ini` beside each image it makes; for the others copy one and change its `hda` line.
Work on copies: `./run.sh x.ini` writes into its image. Always stop with `./stop.sh`: a killed emulator loses the last blocks (stdio buffers).

## Rebuild from nothing (no hands needed)

    ./build.sh                                     # refbench2
    python3 make_msdos.py <folder> hd_dos.img 64   # MS-DOS 6.22; <folder> has Disk1.img, Disk2.img, Disk3.img
    ./make_win31.sh vga     hd_win31.img           # unpacks ../img/win31.iso into win31files/ once, then SETUP /H:VNB.SHH, about 30 s
    ./make_win31.sh vgamono hd_win31_mono.img
    ./make_win31.sh svga    hd_win31_svga.img
    ./bigfonts.sh hd_win31_mono.img hd_win31_mono_big.img
    ./scheme.sh hd_win31.img hd_win31_bw.img m 2   # Control Panel > Color, second "M" = Monochrome
    ./scheme.sh hd_win31_svga.img hd_win31_svga_bw.img m 2 ; ./bigfonts.sh hd_win31_svga_bw.img hd_win31_svga_bw_big.img
    python3 fat16.py clone hd_win31.img hd_win31_small.img 24 WINSRC

SETUP was not clicked through: it takes an answers file (`make_shh.py`), a feature of SETUP itself. It is told to save its CONFIG.SYS / AUTOEXEC.BAT changes, not to make them.

## Tools

- `refbench2.c`: the emulator behind a socket. Commands: `shot`, `wait`, `key`, `down`, `up`, `type`, `ftype`, `mouse`, `stat`, `text`, `seen`, `settle`, `modes`,
  `vga`, `regs`, `peek`, `floppy`, `runzero`, `quit` (described at the top of the file). `REF_MIPS=3` in the environment holds the guest to 3 million
  instructions a second.
- `rx.py`: the client, with `=<line>`, `until`, `alt`, `ctrl`, `go x y`, `click`, `dbl`, `run <command>`.
- `fat16.py`: images without mtools: new, ls, mkdir, put, get, rm, df, clone, iso, fdget, expand (SZDD only; KWAJ: `../windrv/winiso.py`).
- `make_msdos.py`: a bootable MS-DOS 6.22 hard disk or floppy from the installation disks.
- `tour.sh <image> <prefix> [/S|/3]`: the same walk through Windows with pictures. `enh.py`: try SYSTEM.INI / CONFIG.SYS changes.
- `figures.sh`, `slow.sh`: the figures below. `figures.sh` needs a floppy too: `python3 make_msdos.py <folder> floppy fdd_work.img`.
- From another computer: `sh.sh` runs a command here over ssh, `getshots.sh` fetches pictures as PNG; `sheet.py`, `onebit.py` work on those.

## Figures (raw: `figures_pi_2026-12-24.txt`)

Measured on the author's Pi 5 on 2026-12-24. The lines about the DOS prompt and the free memory were measured with an earlier DOS disk, not with
MS-DOS 6.22, and `slow.sh` then waited with `settle 8000 80000`. They were not measured again.

"Idle" = video memory stopped changing. Disk time is nearly nothing in this emulator, so an SD card adds to these times.

| From, to | Instructions | At 3 M/s |
|---|---|---|
| power-on to "Booting from ..." (SeaBIOS, 2.5 s of it its menu wait) | 5.4 M | 4.3 s |
| "Booting from Hard Disk" to `C:\>` | about 0.8 M + a timed wait of about 2 s | 2.1 s |
| the same from the floppy | same kind; not run at a held pace | - |
| `WIN /S` to an idle Program Manager | 10.4 to 10.8 M | 3.6 s |
| `WIN /3` to an idle Program Manager | 39.0 to 40.1 M | about 13 s, worked out |
| `WIN /3` with `Paging=Off` in [386Enh] | 15.2 M (one run, not in the raw file) | about 5 s, worked out |

At full speed the count to the DOS prompt is 55 to 94 M (hard disk) and 67 to 101 M (floppy). Nearly all of that is DOS spinning in its timed
wait, so it follows the host's speed and says nothing about work.

Rates on the Pi, with other jobs loading it (load 8 to 10), so low and scattered: DOS prompt 27 to 49 M/s, `WIN /S` start 16 to 21,
`WIN /3` start 18 to 27, idle standard mode 22 to 24, idle enhanced mode 11 to 15. Neither DOS nor Windows stops the CPU when idle.

- **Memory:** enhanced mode comes up at 2, 3, 4 and 8 MB, standard mode at 4 and 8 MB. At 2 and 3 MB only Program Manager
  and its About box were tried.
- **Disk:** MS-DOS 6.22 (all three disks in C:\DOS, 6.0 MB) + the full Windows = 14.6 MB (`fat16.py df hd_win31_small.img`, 2026-12-26). The swap file
  takes what is free; with `Paging=Off` there is none.
- **Swap off is worth having on the notebook:** 24 M fewer instructions at start and no SD writes. With 8 MB, 6.7 MB stayed free (earlier DOS).

## What Windows asks of the machine

- **Video:** text 3; start logo 12h (0Fh with the mono install); in enhanced mode also a short 10h; then 12h (VGA), **11h** (mono), **6Ah** (SVGA).
  The driver of an enhanced-mode start sets SVGA with registers directly. A full-screen DOS box goes back to text 720 dots wide.
  A windowed DOS box in enhanced mode switches the BIOS mode byte 3 / 11h many times a second: do not key anything costly to it.
- **SVGA:** `vgabios.bin` sets 800 x 600 x 16, with 256 KB of video memory too.
- **Mouse:** the PS/2 port works in both modes, with double clicks. One packet carries at most 127 counts; Windows doubles steps of 4 and up.
- **Enhanced mode and the BIOS area:** without `EMMExclude=E000-EFFF`, `WIN /3` falls back to DOS without a word while USER loads (last line of
  BOOTLOG.TXT: `INIT=Display Resources`). `WIN /D:X` cures it, `/D:F`, `/D:S`, `/D:V` do not. Either half of the segment alone is not
  enough. Reason, as far as seen: SeaBIOS is 128 KB, its stack was seen at E000:FFxx, and Windows takes the segment for free address space.
- `VirtualHDIrq` and `32BitDiskAccess` did not have to be touched. SMARTDRV and EMM386 are not loaded and were not tried.

## Good to know

- CONFIG.SYS / AUTOEXEC.BAT need CR LF.
- The ISO's file names have a stray zero byte (`8514.DR_\0;1`); `fat16.py iso` drops it.
- Most `*.??_` files of Windows are KWAJ, not SZDD: EXPAND.EXE inside the PC unpacks them, and so does `../windrv/winiso.py`.

## Display setups for a 1-bit panel

This comparison was made before `../windrv` had an 800 x 600 mono driver; the notebook now uses that driver, and the firmware does the conversion that
`onebit.py` tried here (`../vga/README.md`). The pictures named are not in this repository. `1bit_*` are screens of the 16-colour drivers turned to black
and white by `onebit.py`.

| Setup | Pictures | Judgement |
|---|---|---|
| **SVGA 800 x 600, "Monochrome" scheme, 8514 fonts, dark grey as checkerboard** | `1bit_grey_svga_bw_big_*` | **Best.** Fills the panel dot for dot, large letters, crisp |
| **"VGA with Monochrome display", 8514 fonts** | `mono_big_*` | **Very close second**, and the simplest to build: mode 11h is already 1 bit a dot |
| the same with the normal fonts | `mono_*` | equally clean, but letters are small |
| 16 colours, scheme "Monochrome" | `vga_bw_*`, `1bit_vga_bw_*` | good, but only after the conversion below |
| 16 colours, default scheme, by brightness | `1bit_enh_program_manager`, `1bit_svga_program_manager` | usable |
| ordered dither of everything | `1bit_dither_*` | poor: light grey surfaces turn to speckle behind titles |

- Windows with its mono driver looks much like System 7: white windows, black title bars, stippled scroll bars, icons drawn for black and white.
- **The rule for converting 16 colours:** light grey (C0C0C0) to white, dark grey (808080) to a **checkerboard**, the rest by brightness.
  With dark grey as plain black, greyed-out menu words look enabled: compare "Pick" in `1bit_svga_bw_big_paintbrush` and `1bit_grey_svga_bw_big_paintbrush`.
- **Letters:** 800 x 600 on 6 inches is about 167 dots an inch, against the 96 the normal fonts are made for. The 8514 fonts are made for 120. SETUP does not copy
  them for VGA; `bigfonts.sh` does. The three SYSTEM.INI fonts change menus, titles, dialogs and Notepad only; icon titles and
  File Manager need the 8514 MS Sans Serif in WIN.INI [fonts] as well (the script does both). TrueType text (Write) does not grow. Some windows get tight
  (`mono_big_write`: the page line is cut).
- 640 x 480 dot for dot leaves a border on the panel. There is no 800 x 600 mono driver on the ISO: `../windrv/make_vnbmono.py` makes one.
- **Schemes in Control Panel > Color,** the same 22 in both installs, besides "Windows Default": Arizona, Black Leather Jacket, Bordeaux, Cinnamon, Designer,
  Emerald City, Fluorescent, Hotdog Stand, LCD Default Screen Settings, LCD Reversed - Dark, LCD Reversed - Light, Mahogany, Monochrome, Ocean, Pastel,
  Patchwork, Plasma Power Saver, Rugby, The Blues, Tweed, Valentine, Wingtips. Only "Monochrome" was tried.
- Not tried: the Hercules and Olivetti drivers.
