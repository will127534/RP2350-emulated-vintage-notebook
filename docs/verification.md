# What was tested, and how

Results from November and December 2026. They belong to several versions of boards, case and firmware, and most of them to one or two boards at room temperature. Read them as
"this worked here", not as a specification. The raw logs are not in this repository, except where a link is given.

- [Simulation and design checks](#simulation-and-design-checks)
- [Measured on the hardware](#measured-on-the-hardware)
- [Emulators](#emulators)
- [Checks of this repository](#checks-of-this-repository)
- [Not tested](#not-tested)

## Simulation and design checks

Nothing in this section was measured on hardware.

| What | How | Result |
|---|---|---|
| Joining two cells and USB | ngspice, six circuits compared: a fuller cell inserted, the active cell pulled, USB pulled, a weak USB source | with the first circuit 119 mA would flow into the other cell; with the NID5100 ideal diodes practically none |
| Supply when the load or USB changes | averaged regulator models | USB pulled under load: VSYS not below 3.616 V. Load step from 0.12 to 0.75 A: 3.3 V dips by about 40 mV |
| Plugging in USB | cable and input capacitor model | ringing with peaks up to 9.8 V |
| 5 V boost switching on | averaged model | 3.53 A inrush |
| Charger temperature input | divider model, open wire | an open wire can switch temperature supervision and charge end off, so the resistor R3 moved next to the charger |
| Pins | all 48 GPIOs of the firmware against the KiCad netlist | all numbers right, but the firmware drove GPIO46 as an LED, which could have held the power on. Fixed |
| Virtual notebook | the real Mac firmware (then still the Mac Plus version) on a PC, with models of panel, codec, PSRAM and USB hub wired from the netlists: [sim/](../firmware/pico-mac/sim/README.md) | 13 of 13 wiring checks, System 7 reaches its desktop, keyboard found behind the hub |
| Panel and sound timing | cycle model of the PIO programs | 257 writes for 256 bytes at 100 ns each, where the panel needs 250 ns. Fixed: 256 writes at 266.7 ns. All 80 I2S slots right |
| Boards | KiCad rule checks, netlist against pads, pin-outs against datasheets, placement against the assembler's data | see [known issue](../hardware/README.md#known-issue) |
| Case, fit | clearances between all parts, hinge cable followed from closed to 184 degrees | the cable keeps a 3 mm bend radius up to about 133 degrees |
| Case, printing | every part sliced, layers checked for bridges, thin walls and holes | the settings in [case/README.md](../case/README.md#printing) |
| Battery door latch, trackpad hinge, magnet arm | finite elements built from the slicer's own tool paths, weaker between layers | an earlier latch was predicted to break at 2.7 to 3.6 N, so it was redesigned |

The wiring step of the virtual notebook was run again on the schematics in this repository on 2026-12-26: 48 GPIOs, 13 of 13 checks passed.

## Measured on the hardware

| What | Result |
|---|---|
| 3.3 V supply | 3.317 V (read through the keyboard chip's internal reference) |
| Running from a battery input | from a bench supply: works from 4.2 down to 3.0 V on the left input, stays on when USB is pulled; the right input also runs the board |
| Current at 3.8 V | 35 mA with a small test program at 150 MHz, Wi-Fi and 5 V off; ESP32 idle (Espressif's AT firmware) + 79 mA; keypad light at full + 174 mA |
| 5 V boost switching on | 1.25 A peak, nothing plugged in. Not the case of the model above |
| Charging | right cell 3.997 to 4.036 V in 5 min 20 s, still rising |
| Core voltage at 300 MHz | 1.10 V: 4 of 4 starts crashed. 1.20 V: 6 of 6 starts good, then 545 s without a fault |
| PSRAM | 16 MB, four patterns, no errors at 75 MHz; 60 s with flash traffic good at 100 and 132 MHz; errors from 138 MHz. The part is rated for 104 MHz |
| Flash | 16 MB image written and verified |
| SD card, 4-bit test program | 4,000 blocks at 25 MHz and 8,000 at 50 MHz without a bad one; one of three sampling points works at 50 MHz. **The firmware uses SPI instead**: [pin map](pinmap.md#sd-card-what-the-board-can-do-and-what-the-firmware-does) |
| SD card, Mac firmware (SPI) | Mac Plus version: 414 reads and 235 writes without an error in the first test. Later at 25 MHz: one read error in about 100,000 reads; the firmware now repeats such a read. A whole 178 MB film then played with no card error |
| USB | devices found on all three ports and behind the hub; as a USB device 4 MB written and read back with the same checksum |
| I2C bus | 500 of 500 transfers at 50 to 400 kHz |
| Display | no visible tearing at 30.8 pictures a second after the picture was tied to the panel's own timing |
| Sound | both digital channels bit for bit through a loop; headphone tones recorded (left channel); plug detection; speakers measured with a microphone on the Mac side (tone and start-up chime). On one of the two boards the speakers gave a pop and then stayed silent; the cause was not found |
| Clock | 13 ppm slow against the RP2350's crystal; kept the right time through a power-off of about a minute (longer not tried) |
| Lid sensor | a magnet puts the Mac to sleep; waking was forced from the debugger |
| Video from the card (Mac Plus version) | Bad Apple at 29.9 pictures a second, no gaps in the sound |
| Wi-Fi and Bluetooth | scan, PPP, web pages with pictures, a Bluetooth LE mouse at the same time |

## Emulators

| What | Result |
|---|---|
| Mac, start | Mac Plus version: pointer movement during the memory test gave a Sad Mac. Fixed: 16 of 16 cold starts with injected pointer movement |
| 386, single instructions | 1,274,890 recorded cases against a corrected tiny386: no counted failure. Results that the manual leaves undefined, limits of the reference and instructions of later processors are listed apart: [FINDINGS](../firmware/x86/tests/FINDINGS.md) |
| 386, whole machine | DOS, Norton SI, Windows 3.1 in both modes and programs in it, step by step against tiny386: registers, flags, ports, memory: [cosim](../firmware/x86/cosim/README.md) |
| 386, assembly path | the core built as Cortex-M33 code and run on a Raspberry Pi 5 in 32-bit mode, against the C version: recorded programs and random cases: [asmcheck](../firmware/x86/asmcheck/README.md) |
| 387 | 12.5 million cases against the x87 of a real PC processor. Differences only in the transcendental functions (sine, logarithm and so on): [fpu](../firmware/x86/tests/fpu/README.md) |
| PC on the notebook | MS-DOS 6.22, Windows 3.1, modem, Norton SI, TOPBENCH, Landmark, 3DBench. Doom's timedemo in grey on the full panel: 8.5 pictures a second |
| PC, USB devices | tested with simulated reports and storage, apart from the port tests above |

How to run these programs yourself: [firmware/DEVELOPMENT.md](../firmware/DEVELOPMENT.md).

## This repository on the author's notebook

On 2026-12-26 the firmware was built from a fresh copy of this repository on Windows, with the commands of [firmware/README.md](../firmware/README.md) and the
author's own ROM, System disk, MS-DOS disks and alert sounds, and tried on the notebook through the debug probe. Nobody touched the notebook: keys and
pointer were injected, pictures were read from the screen memory, and sound was recorded from the headphone jack.

| What | Result |
|---|---|
| Mac and chooser, as built | the same bytes as the image the notebook was running, apart from the build date and the start-up disk |
| Keyboard binary | built again from `firmware/keyboard` in QMK: equal to `kbd_fw.h` but for one digit of the build date |
| Menu at power-on | appears after a cold reset; with no key the Macintosh starts |
| Mac start | Finder with the start-up disk and both disk images of the SD card |
| Lid | with the lid shut the Mac sleeps; told that the lid is open it wakes and carries on |
| Notebook program | keyboard light down and up one step, seen in the firmware; Wi-Fi status and a list of 8 networks from the modem; Bluetooth status; Find runs and answers |
| Internet | MacWeb dials, shows the modem's own page, then loads example.com |
| Clock chip | equal to the test computer's clock to the second |
| Keyboard and trackpad | both answer on I2C, no failed transfers |
| Cells | right cell 4.11 V, left bay empty, as fitted |
| Display | 0 losses of the panel's sync in 16,000 pictures |
| Film from the SD card | Bad Apple: 30.6 pictures a second, steady sound, 700 card reads without an error |
| Restart from the Special menu | back in the Finder; the start-up chime on the headphone line |
| Menu, by injected keys | a key moves the choice to Windows, Return starts the PC |
| PC part | flashed with verify. MS-DOS 6.22 starts from the disk in flash (`ver`), with no access to the card |
| PC with the author's SD card | Windows 3.1 in enhanced mode from `PC/WIN31.HDD`, 42 s after the choice; the card's file system checks without an error |
| DOS box in Windows | opened with typed keys; `ver` and `mem` answer; back to Program Manager |
| PC sound | test tone: 444 Hz on the headphone line; no under-runs |
| Modem port | `echo ATI>com1` in DOS: 5 bytes out, the ESP32's answer back |
| PC, other parts | keyboard chip and trackpad answer; hub and keyboard on USB; battery told to the PC through APM (right cell 4.09 V, 96 %) |
| ESP32 download mode | entered by pulling connector pin 1 low and restarting the RP2350: [bringup.md](bringup.md#wi-fi-modem-esp32-c3) |

Not tried there: real fingers on keys and trackpad, the speakers (a plug was in the jack), a Bluetooth mouse moving the pointer, USB devices on the three
ports, the notebook as a USB device, a real magnet at the lid sensor, and making `PC/WIN31.HDD` on a card that has none.

## Checks of this repository

`python tools/check_repo.py` checks script permissions, Python and shell syntax, imports between folders, links, archives, and that no ROM, disk image, key or private
path got in. Run it before a commit.

## Not tested

- Control-loop stability of the converters; radiated emissions; a full signal-integrity simulation of PSRAM and SD card.
- A complete record of: changing from one cell to the other under load, the end of a charge, the temperature cut-off, heat of the chargers.
- The 5 V supply for USB devices was not measured with a meter.
- Right headphone channel, headset microphone, speakers on the PC side.
- Keys held at switch-on for the Mac or PC shortcut, and Esc for the keyboard chip's boot loader.
- Many lid cycles, drops, long life of the printed springs and of the hinge cable.
- More than a couple of boards, and temperatures other than room temperature.
