# vnbvga: our VGA, and its picture on a 1-bit 800 x 600 panel

`vnbvga.h` (the interface), `vnbvga.c` (registers and video memory), `vnbrender.c` (the pictures). Written here; tiny386's
`vga.c` was the behaviour to compare with. No malloc, no libc beyond mem*. `test/` is not part of the product.

It runs on the notebook: the machine on core 1, the renderer on core 0 (`../board/pcboot.c`). For the Cortex-M33 (gcc 10.3, -O2): 19.9 KB of code
and constants, 23.5 KB with the grey pictures (`-DVNB_GREY`, the firmware's default), 2.4 KB of state, about 2.7 KB of stack in the renderer.

The figures on this page were measured on the author's Raspberry Pi 5 and notebook on 24 and 25 December 2026. The recordings and logs are not in this
repository. The DOS frames among them were recorded with an earlier DOS disk, not MS-DOS 6.22.

## How a write works

Plane p of VGA address a is byte 4a + p of the video memory, so one 32-bit word is what a latch holds. Every planar write,
in all four write modes and with every option, is

    new word = (E & p) ^ q          E = the CPU's byte, rotated, on all four planes (one multiply, one rotate)
    new word = old ^ ((old ^ new) & map mask)      only when the map mask is not 15

`p` and `q` hold set/reset, its enable, the function, the bit mask and the latch. They are worked out again (about 20
operations) only at the first write after a register or the latch has changed, so a run of writes costs the two lines above.
Write mode 2 takes E from a 16-word table (64 bytes, the only table in the write path; constant). A plain write is about 30 M33 instructions,
one load and one store of video memory at most, and one byte store into the change flags. REP STOS / MOVS have entry points
of their own (`vnbvga_mem_fill`, `_write_run`, `_read_run`, `_copy`) with the same result as one access after another.

**What changed** is kept by video address, not by line: one byte for each 64 VGA addresses (1 KB in all). It is one store in
the write path, holds whatever the line length or start address is, and, being bytes, loses nothing if the renderer runs on
the other core. A line is drawn again if a block it touches changed; a text row likewise; a change of mode, palette, font or start
address draws everything.

## Speed (Pi 5, one core, 64-bit; best of three; `test/bench`)

| million a second | reference | ours | |
|---|---|---|---|
| write mode 0, plain byte | 108 | 238 | x 2.2 |
| write mode 0, one plane by the map mask | 111 | 213 | x 1.9 |
| set/reset + xor + bit mask, read then write | 78 | 98 | x 1.3 |
| the same with an OUT to the bit mask before each | 62 | 76 | x 1.2 |
| write mode 3 / 2, read then write | 79 / 88 | 99 / 98 | x 1.3 / 1.1 |
| latched copy, runs of 80 (REP MOVSB) | 98 | 1048 | x 10.6 |
| solid fill, runs of 80 (REP STOSB) | 111 | 1536 | x 13.8 |
| one plane from RAM, runs of 80 (REP MOVSB) | 111 | 595 | x 5.4 |
| recorded Windows sessions, all accesses one by one (mono / 640 / 800) | 102 / 95 / 89 | 136 / 121 / 117 | x 1.3 |

A full picture for the panel (all lines): 640 x 480 in two colours 85 us, enlarged 402 us; 16 colours 640 x 480 220 us, 800 x 600 339 us, 800 x 600 with
`VNB_DITHER` 640-1300 us. Nothing changed: 3-8 us.
The reference has no run functions for planar modes: its column is what it does today, byte by byte.
CPU time, on a Pi that was also busy with other jobs.

The rows "latched copy" and "solid fill" measure `vnbvga_mem_copy` and `vnbvga_mem_fill`. Nothing in the firmware calls them yet: the machine's
interface (`../pc/video_if.h`) has no REP STOS and no video-to-video REP MOVS, so those come as single accesses or as a run from a buffer
(`vnbvga_mem_write_run`).

The Pi has caches the RP2350 lacks: in PSRAM the reads count, and there a plain write reads nothing. This table was not timed on the RP2350.

## Modelled

Sequencer, graphics controller, attribute controller with its flip-flop, CRTC (write protection of 0-7), DAC and PEL mask, all
with read-back. Text: 8 and 9 dot cells, both font maps, cursor, blinking or bright backgrounds, underline, preset row scan, 40
columns. Graphics: planar 16 colours, CGA 4 colours and 2 colours (interleaved lines), 256 colours; write modes 0-3, read modes
0-1; odd/even, chain-4; start address, line compare, panning, AR10 bit 5, double scan, half dot clock.

3DAh comes from the host's clock (`vnbvga_set_clock`): frames of 449 or 525 lines of 31.78 us as the CRTC says, display enable for
every line, retrace pulse 0.83 ms (long on purpose: a host clock in coarse steps would miss 64 us).

**Not modelled:** the retrace interrupt; the split screen in text modes; CR17 word/byte addressing apart from what the display
needs; DAC in 8 bits; overscan colour (the margin is black); screen off by SR1 bit 5; CR19h and up read 0. Odd/even writes
ignore the bit mask and set/reset, as in the reference. AR12 masks the planes as on a VGA (the reference knows only the value 1).

## VBE (1CEh / 1CFh)

With no answer at all (`NOVBE=1`, reads give FFFFh) this vgabios still reports modes 3, 12h and 6Ah as set; the pictures of that case were not
looked at. Ours has the ID (B0C5h) and 4 x 64 KB, and says of itself 800 x 600 at **4 bits**: the BIOS then sets 102h and 6Ah and refuses 101h
and 111h (AX = 014Fh), tested by `test/vbetest.sh`. "Enable" is refused for anything but 4 bits. That is the one read in which we differ from the reference (index 3: 4, not 20h).

## The 1-bit picture

`vnbvga_render_1bpp(v, frame, 800, 600, 100)` writes the panel's frame directly and returns 1 if it wrote anything (`changed_y0`,
`changed_y1`: which lines). Options in `v->opt`: `VNB_BLACK_IS_1`, `VNB_LSB_LEFT` for the panel's wiring, and the ones below.

- **Text**: a cell is 10 x 24, 80 x 25 fills the panel. On a
  4:3 screen that is the shape the VGA's 9 x 16 cell had. The 16 lines become 24 by doubling only the lines *between* the flat
  strokes of the letters, so all flat strokes stay one line thick. `VNB_TEXT_1TO1` gives 9 x 16 centred: sharper on paper, small on
  the panel. In each cell the lighter colour is white, so inverse video and selected bars look as they should; EGA grey as a
  background counts as white. Coloured backgrounds get dots: 1 in 32 where the background is nearly black (under light letters) or nearly white (under dark
  letters), 1 in 8 for the rest, and never next to a letter's dot. All 240 pairs of different colours are legible. 1 in 8 under blue (Volkov Commander, Norton) was tried and was too
  busy. Lost: bright and normal letters look the same. `VNB_TEXT_NEGATIVE`: black on white.
- **Two colours** (mode 11h; any palette that is only black and white; found by itself): copied, no dither. `VNB_ENLARGE` makes 800 x 600 of
  640 x 480 by adding every fifth column and line. The added dot is black only where a stroke goes on through it, straight or
  slanted, so thin strokes stay thin and do not break. Doubling instead (`VNB_ENL_COPY`) makes every fourth stem
  fat. **By eye the enlarged picture is the better one** (larger letters, no black frame, no
  damage to text); fine 50 % patterns show a faint five-dot rhythm, and white letters in black bars get uneven stems.
- **16 colours**, 640 dots and wider (modes 10h, 12h, 6Ah): the default is the rule found in `../ref`: light grey white, dark grey a checkerboard, the rest
  black or white by brightness (160 of 255 and up is white). From the same four frames ours gives the same dots as `ref/onebit.py`, 0 differ
  (`test/frompic`, `cmpref.py`). Its limit: light grey *on white* disappears ("Disabled" in the default colour scheme's sample), so use it with the
  "Monochrome" scheme. `VNB_DITHER` gives every brightness a pattern instead, for coloured schemes and pictures: steps of an eighth, each
  with its own 8 x 8 pattern; light grey has as many dots on the black as on the white squares of a checkerboard, so Windows' own checkerboard
  greys come out even wherever they start; and pattern dots beside a pure black or white dot are left out, which keeps letters on grey readable.
  How the patterns came about: [three steps side by side](../../../docs/images/pc_dither_steps.png).
- **320 x 200**: doubled to 640 x 400, always with patterns (these are games and pictures): 4 x 4 ordered dither in 256 colours and CGA modes, the
  patterns above in mode 0Dh.
- **Mode changes** cost nothing by themselves: the registers are looked at when a picture is drawn, and only a picture that is really another one is drawn
  again in full. A screen found switched off keeps its picture for three calls before it goes black. `dir` in a windowed DOS box in
  enhanced mode: 414-460 calls, not one full redraw.

## The flat path: Windows' mono screen as plain memory

For `VNBMONO.DRV` (made by `../windrv/make_vnbmono.py`). While it is on, plane 0 lives in a 64 KB buffer of the host's (`flat_buf`), the CPU core reads and writes A0000-AFFFF
there by itself (`vnb386_direct`, `../cpu/vnb386_ext.h`), and the panel's picture is the buffer's first 60,000 bytes. No `iomem_*` call is made by the CPU.

**When it is right** (`flat_fits()` in `vnbvga.c`; worked out from the registers, not from the mode number). A stored byte must land unchanged in plane 0 and nowhere else, a loaded
byte must be plane 0, and plane 0 must be the picture. All of:

- SR02 = 1 (map mask); SR04 bit 3 = 0 (not chain-4); GR01 bit 0 = 0 (no set/reset in plane 0; GR00 is then without effect); GR03 = 0 (no rotation, no function);
  GR04 bits 0-1 = 0 (plane 0 is read); GR05 bits 0, 1, 3, 4 = 0 (write mode 0, read mode 0, not odd/even; GR02 and GR07 are then without effect); GR06 bit 3 = 0 (window at A0000); GR08 = FF;
  3C2h bit 1 = 1 (memory on).
- `vnbvga_flat_picture()` in `vnbrender.c`: screen on (3C0h index bit 5), graphics, planar, 800 x 600, one dot a dot, each line once, 100 bytes a line, start 0, no panning, no split;
  AR12 bit 0 = 1, and every colour the enabled planes can make is pure white if odd, pure black if even. So planes 1-3 may hold anything.

**In:** `vnbvga_flat_poll()` (once a run slice) looks 16 slices after the last VGA port write, so that a program that sets registers all the time does not copy 64 KB each time.
**Out:** at once, inside the port write after which one of the conditions is false; for the Bochs registers (1CFh) before the write. A write that changes nothing that counts leaves it on.
**Carry-over:** all 64 K bytes of plane 0, both ways, with the driver's pointer store at EA60h-ED3Fh; planes 1-3 stay where they are. On leaving, all change flags are set (the renderer looks at
everything once). `vnbvga_mem_*` stay right all the time (`kind` = FLAT): the BIOS uses them.

**The picture.** Nobody sees the writes, so `flat_1bpp()` compares all 15,000 words with the frame, writes what differs and reports the lines. On the board both are in on-chip RAM and
core 0 does it once a panel picture. Handing the buffer itself to the panel's driver was not done: the driver wants 1 = black, and without knowing the lines it would turn all 75 strips
for each picture. Writes behind the picture cost nothing.

**Switch:** no `video_vnb_flat(buf)` call, no flat path; `VNB_FLAT=0` for `pcbench`, `pc.py ... go flat=0` on the board. With tiny386's CPU (no `vnb386_direct`) it is off by itself.

**The one thing a guest can see: the latch.** A read of video memory loads the VGA's latch, and nobody sees the reads. After leaving, the latch is what it was before the path was entered. A program would have to read
in this state, *then* set write mode 1 (or a function or bit mask) and write without reading again. Windows' VDD does something like it when it takes the screen: it stores the latch at
ED40h and keeps the byte. That byte, twice, was the only difference found below.

**Proof** (`test/`, 2026-12-24; `flatpc.sh`, `flatpc.py`, `flatcmp.sh`; every run has the same instruction count on both sides):

| Session, path off against on | instructions | pictures compared (60 a second), different ones among them | equal | end states (registers, 8 MB, 256 KB video memory) | entered / left |
|---|---|---|---|---|---|
| `WIN /3`, 8514 fonts | 4,428 M | 13,297, 3,094 | all, and 23 of 23 shots | end and in the first full-screen DOS box: equal; in the second: 2 bytes (the latch) | 7 / 6 |
| `WIN /3`, normal fonts | 4,428 M | 13,297, 3,066 | all, 23 of 23 | the same, the same 2 bytes | 7 / 6 |
| `WIN /S`, 8514 fonts | 4,149 M | 12,449, 3,046 | all, 19 of 19 | DOS box and end: equal | 3 / 2 |
| `WIN /3`, Microsoft's 16-colour VGA driver | 4,427 M | 13,293, 2,995 | all, 23 of 23 | all three equal | 0 / 0 |

Each session: DOS, Windows, menu, File Manager opened, moved, sized, full screen, Notepad typed full and scrolled, Write, pointer, DOS box full screen (enhanced: window, full, window, full), closed, Control Panel, out to DOS, in again.
That the 2 bytes are the latch: with the path gone in and out of but the CPU not told (`VNB_FLAT=2`) nothing differs from "off"; with the latch cleared at each leaving in both (5 against 6) nothing differs either.

Left at (enhanced mode, times in the log of a `-DVNB_FLAT_STAT` build): 3C0h with the screen-on bit clear, each of the 3 times a DOS box takes the whole screen; 1CFh, the first thing the VGA BIOS
writes at a mode set, on the way out to DOS;
and twice SR02 = 0Fh inside Windows, once while File Manager's window was moved and once around the opening of Control Panel, each followed by about 17,000 writes and on again in the
same millisecond of the guest (not seen in standard mode, so probably the VDD; not looked into). Standard mode: 1CFh, at the DOS box and at the end.

`test/flatfuzz`: 300,000 rounds of random registers around this state, 8.8 million accesses, 49,000 entries and leavings, 100,000 pictures (latch handed over): no difference.
**A planted fault** (the pointer store not carried back) is found: 448 bytes of the end state differ, the fuzz test reports it within 50 rounds. The session's *pictures* did not show it.

**Gain** (`test/flatgain.py`: the Pi's own instructions for the same guest instructions, guest at 4 M/s, enhanced mode; the machine alone, no drawing):

| | guest | off | on | less |
|---|---|---|---|---|
| `win /3`, 11 s | 44.0 M | 2,469 M | 2,457 M | 0.5 % |
| idle, 2 s | 8.0 | 476.5 | 476.5 | 0 |
| menu, 4 times | 8.0 | 476 | 467 | 1.8 % |
| File Manager to full screen and back, 3 times | 15.6 | 950 | 833 | **12.4 %** |
| Write, 10 pages down | 14.0 | 746 | 703 | 5.7 % |
| Write, 20 lines down | 14.4 | 792 | 718 | 9.3 % |
| pointer, 60 steps | 4.8 | 403 | 259 | **36 %** |

These include the waiting between keys, in which Windows spins; the Pi is not the RP2350, where the way through the calls costs more. With 60 pictures a second drawn on the same core the comparison costs about 1.6 % when nothing changes.
CPU calls to `iomem_*`, whole enhanced session: 13.6 million without, 2.6 million with it. Between two shots with the path on all the time there was not one; the rest are text screens, full-screen DOS boxes and mode changes.

## In ../pc

`video_vnb.c` / `video_vnb.h` implement `../pc/video_if.h`: `video_vnb_init(&cfg.video, &v, vram, 256 K, frame, 800, 600, 100, clock)`. Add `video_vnb.c`, `vnbvga.c`,
`vnbrender.c` in place of `video_ref.c` and tiny386's `vga.c` and `pci.c`. For `pcbench` as it is: `test/buildpc.sh [CPU source]` builds
`test/pcbench_vnb` (it only reads `../pc`; -DAS_VIDEO_REF gives our VGA the stand-in's entry point); `VNB_PGM=<file>` in the environment makes each `shot` also
write the panel's picture, `VNB_OPT=<n>` sets the options. `pcbench`'s own frame is 720 x 480, so in 800 x 600 only the panel's picture is whole.
`test/regresspc.sh` runs that folder's `regress.sh` on a copy, port 7095: every line ok, BIOS calls the same as `bt_good.txt`.

## Tests (`test/`, on a Linux computer with tiny386 in `../../tiny386`)

The recordings (`*.vlog`), `boot.ini` and the test disks these scripts use are not included; `build.sh` builds, and `fuzz` and `bench` need no input.
What each script wants: [../../DEVELOPMENT.md](../../DEVELOPMENT.md). From another computer: `test/sync.sh "<command>"`.

- `build.sh`; `start.sh <ini> [log]`: the reference PC with a recorder of everything the guest does to the VGA (`refrec`, port 7095,
  commands by `xc.py`); `win.sh mono|vga|svga` and `session.py`: Windows. `modes.py`: every BIOS mode through `mkboot.py`'s boot sector.
- `replay <log> [-o dir] [-opt n] [-every n] [-time]`: the log into both VGAs; compares every value read, video memory and the picture
  at each mark, and the 1-bit picture kept up to date from the flags against one drawn from nothing.
- `fuzz <seed> <rounds>`: random registers, accesses and runs into both.
- `OWN=1 start.sh ...` / `OWN=1 win.sh ...`: the same PC **on our VGA** (`refown`).
- `costrun.sh`, `actions.py`, `cost`: the driver figures. `all.sh`: everything. `bench`, `bwscheme.py`, `getpics.sh` (pictures to another computer as PNG).

Results, 2026-12-24 (`test/all.sh`):

- Replay against the reference, 227 frames of 800 x 600: BIOS modes 0-7, 0Dh-13h, 6Ah, VBE 102h with text, dots, scrolling, cursors, fonts, palettes (63);
  DOS and Volkov Commander (4); 256 attributes (2); Windows 3.1 sessions with mono, 16-colour and 800 x 600 drivers (60); the actions of the driver comparison (84);
  enhanced mode with a DOS box, full screen and in a window (14): **0 pixels, 0 bytes of video memory, 0 port reads and 0 memory reads
  differ**. 3DAh is not compared (the clocks differ); VBE index 3 differs on purpose.
- Fuzz, 2026-12-26: `fuzz <seed> 2000` for seeds 1 to 32 and `fuzz <seed> 20000` for seeds 1 to 4, together 1.37 million accesses and runs and
  36,000 pictures: no wrong read, no difference in video memory, latch or picture. Not compared: pictures of more than 64 text rows, which the
  reference does not draw (about 1 in 20).
- The 1-bit picture kept up to date is the same as one drawn from nothing in all of these.
- The reference PC on our VGA: DOS, Windows with the three drivers through the same session, all BIOS modes. 52 of 63 BIOS mode pictures are the
  same as the reference's; the other 11 are text screens taken live, where the cursor and the blinking are in another phase (with the phases held
  equal, in the replay, they are the same).

Not tested: games and 256-colour pictures as dots (only their colour pictures were compared), split screen and panning in a real program, 132 columns.

## Chain-4, the CPU's window and 256 colours

- **The 128 KB window** (GR6 memory map 0, A0000-BFFFF): a VGA has 16 address lines to its memory, so without odd/even addressing the second
  half shows the first again (`mirror` in `fold()`; the rule as PCem and 86Box have it, not checked on a real card). Only odd/even addressing uses
  all 128 KB. The reference differs there: in chain-4 it goes on into VGA addresses 4000h-7FFFh, and in planar mode nothing answers. `fuzz` therefore
  asks the reference at the address a VGA would use. No program that was run here sets this map.
- **Chain-4 is an IBM VGA's**, not tiny386's: byte a = plane a & 3, address a & ~3, shown in doubleword mode. While chain-4 is on, the memory is stored turned (`turn()`). For comparisons with tiny386 (`fuzz`, `replay`) they are built with
  `-DVNBVGA_TURN=0` (`test/build.sh`).
- `v->win` (`../cpu/memwin.h`): when the CPU may write bytes by itself. `VNB_NO_WIN` leaves it out.
- 320 pixels in 256 colours: `game_1bpp()`, a table for each palette; with `VNB_ENLARGE` 800 x 600 (each pair of pixels 3 + 2 dots, each line by the nearest). A new start address draws all lines and clears nothing.

## Grey (`vnbgrey.h`, `vnbgrey.inc`, `-DVNB_GREY`)

Pictures in colour as four real grey levels, for the panel's 2-bit loads (`../board/panel/grey_panel.inc`). `vnbgrey_wants()` says from the registers whether a picture is one (256 colours, CGA, 16 colours; not text, not
two colours, not the flat path); `vnbgrey_render()` writes it as 800 gate lines of 150 bytes in two halves of 60,000 bytes.

- **Shape:** every mode fills 800 x 600, as it filled a 4:3 tube: 320 x 200 becomes 2.5 x 3 dots a pixel, the middle one of five half of each neighbour; 640 x 480 is 5:4, 800 x 600 is 1:1.
- **Colour to grey:** code brightness, times a gain, pressed together (not cut) above 3/4, then light = x/4 + 3x^2/4, then the place between two of the panel's levels, whose lightness is a setting. All of it is in one table of 256 bytes, made anew
  when the palette is written (about 12,000 instructions); so a program that fades costs next to nothing.
- **The gain** follows the picture, 256 colours only: what the lightest 2 % of the dots have is brought to white, at most x 1.7, one sixteenth every four turns (so x 1 to x 1.7 takes 1.5 s). From the picture and not the palette, because Doom's palette
  has a full white that its rooms do not use (their bright end is 175 of 255). Slowly, so that a shot or a fade does not make the room jump; a picture whose bright end is below 48 (fading out) leaves it alone.
- **Dither:** 4 x 4 between neighbouring levels, 49 steps, fixed to the glass (no flicker of its own); 2 x 2 gives 13 and loses Doom's ceilings.

M33 instructions (`test/greycost.sh`), whole picture: **320 x 200 565,000** (the 1-bit picture it replaces: 2.1 - 3.0 million); 640 x 480 x 16 2.1 million, 800 x 600 x 16 1.6 million (Windows' desktop); nothing changed 22,000 - 41,000.
Not counted: waiting for the video memory in the PSRAM. RAM: 3,056 bytes of its own and 44 of settings and counters.

`test/greypic.c`: a state of the VGA (`VNB_STATE=<file>` for `pcbench`: written at each shot) as the panel's picture; `greypic check`: 1,500 random changes of memory, palette, start address and panning on five states, drawn from the change flags against
drawn from nothing: no difference.

## Record: which Windows driver for this panel (2026-12-24)

Made before `../windrv` had its own 800 x 600 two-colour driver, to choose between Microsoft's drivers.

The same keyboard actions in standard mode, the guest held to 3 million instructions a second (the notebook does about 4, `../cpu/README.md`), on
copies of `../ref`'s images. **Instructions, in millions, from the key to the last change on the screen** (`test/actions.py`; one run each;
the two first columns were run twice in part and repeated within 8 %). A third of the number is the seconds it takes at that speed, not counting the VGA's own time.

| | mono 640 x 480 (11h) | 16 colours 640 x 480 (12h) | mono 640 x 480, big fonts | **800 x 600 (6Ah), big fonts** |
|---|---|---|---|---|
| File menu opens | 0.19 | 0.17 | 0.21 | 0.21 |
| Run dialog opens | 0.61 | 0.45 | 0.65 | 0.53 |
| Help starts | 3.3 | 3.7 | 3.3 | 3.9 |
| Help to full screen | **1.5** | 2.5 | **1.4** | 3.3 |
| Help back to a window | **1.8** | 2.8 | **1.8** | 3.5 |
| Notepad starts with a file | 4.4 | 4.3 | 4.3 | 4.3 |
| Notepad to full screen | 0.46 | 0.40 | 0.52 | 0.57 |
| a page down | 0.27-0.32 | 0.25-0.26 | 0.28-0.39 | 0.35-0.40 |
| Notepad closes | 0.96 | 0.85 | 1.05 | 0.94 |

**So the mono driver is not generally the faster one.** Menus, dialogs and text cost the same in all of them (the mono driver is even a little slower at small
things). What differs is large pictures and patterns: the Help window (a big bitmap) takes 0.5 s in mono and 1.1 s in 800 x 600.
What the guest does to the video memory in the same actions (accesses in thousands, writes / reads / port accesses), and our time for them and for
bringing the panel up to date 60 times a second (`test/cost`, Pi 5, ms):

| | 11h big fonts | ms | 12h | ms | 6Ah big fonts | ms |
|---|---|---|---|---|---|---|
| Help to full screen | 163 / 103 / 0 | 2.6 + 1.2 | 265 / 231 / 13 | 5.3 + 2.0 | 387 / 342 / 18 | 8.5 + 3.5 |
| Notepad to full screen | 148 / 48 / 0 | 2.0 + 0.6 | 113 / 42 / 4 | 1.7 + 0.7 | 177 / 74 / 7 | 3.0 + 1.0 |
| a page down | 23 / 5 / 0 | 0.3 + 0.2 | 31 / 3 / 2 | 0.35 + 0.3 | 49 / 6 / 3 | 0.6 + 0.5 |
| File menu | 11 / 9 / 0 | 0.2 + 0.2 | 8 / 5 / 1 | 0.2 + 0.2 | 6 / 25 / 3 | 0.3 + 0.3 |

These milliseconds are the Pi's. The RP2350 is much slower and every access goes to PSRAM. The notebook uses neither of these drivers as they are:
it has the two-colour 800 x 600 driver made by `../windrv/make_vnbmono.py`, with the flat path below.

**By eye**: 800 x 600 with the "Monochrome" scheme and the 8514 fonts is best, every dot of the panel used 1:1 and
more on the screen; the mono driver with `VNB_ENLARGE` fills the panel too, with larger letters and slightly uneven strokes in bold text.
Both are good. SeaBIOS's `vgabios.bin`, unchanged, sets 11h, 12h, 6Ah and VBE 102h on our VGA.
