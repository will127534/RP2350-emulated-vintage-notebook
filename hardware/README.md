# Hardware

![Main board, bottom side with the components](../docs/images/mainboard_components.jpg)

Four boards. Each folder is a complete KiCad project; `fab/` holds Gerbers and drill files, and for the boards that JLCPCB assembled also the parts
list (BOM) and placement file (CPL) in its format.

| Folder | What it does | Layers, thickness | KiCad |
|---|---|---|---|
| `mainboard` | everything except what the three boards below do; the keypad sits directly on its top side | 4, 1.6 mm | 10 |
| `battery_contact` | one under each battery bay: spring contacts, BQ24040 charger, thermistor. Build two | 2, 0.8 mm | 10 |
| `display_adapter` | in the lid: panel connector to the 22-way cable | 2, 0.8 mm | 8 |
| `click_switch` | the button under the trackpad | 2, 0.8 mm | 10 |

The schematics are also here as PDF: [mainboard](mainboard/mainboard_schematic.pdf), [battery_contact](battery_contact/battery_contact_schematic.pdf),
[display_adapter](display_adapter/display_adapter_schematic.pdf), [click_switch](click_switch/click_switch_schematic.pdf). Block diagrams of the
power and USB paths: [../docs/architecture.md](../docs/architecture.md).

| Main board, top side with the keypad | Main board, bottom side |
|---|---|
| ![Top side](../docs/images/mainboard_keyboard.jpg) | ![Bottom side at an angle](../docs/images/mainboard_angle.jpg) |

![Battery contact board, display adapter, click switch board](../docs/images/small_boards.jpg)

From left to right: battery contact board, display adapter, click switch board (not to the same scale).

Open `display_adapter` with KiCad 8, or save it under another name first: newer versions convert the file.

## Known issue

`mainboard.kicad_pcb` is the latest board file. It differs from the boards that were made (fabrication files of 2026-12-04) in one place: the bottom-side
trace of `/core/MCU_USB_DN` near (122.1, 16.05). The new piece, 0.99 mm long, is 0.15 mm wide where the board's own rule for USB asks for 0.20 mm, so the
design-rule check reports **one error** (`track_width`). Nothing is unconnected and the electrical rules check is clean. Widen that piece to
0.20 mm and plot new Gerbers before ordering, or accept it knowingly. The Gerbers in `mainboard/fab` were plotted from this file, with that trace as it is.

The check also gives 82 warnings (footprints that were edited on the board, silkscreen near the edge).

Two more things to know before you copy the design:

- **U6, the 1.8 V regulator of the codec (LP5912), has 23 uF at its output** (C61 22 uF and C62 1 uF). Its datasheet allows 10 uF at most. The
  made boards work with it. For a new order, 4.7 uF for C61 fits the same land.
- **Ports B and C carry 5 V whenever the notebook is the USB host.** There is no check that something is plugged in, which the USB Type-C specification asks for.

## Parts you fit yourself

Not in the assembly files:

| Board | Part | |
|---|---|---|
| mainboard | U3 | PSRAM IS66WVS16M8FBLL-104NLI |
| mainboard | J4 | headset jack SJ-43615TS-SMT-TR (Same Sky) |
| mainboard | J5, J6 | speaker wires, CMS-181325-078L100 (Same Sky) |
| mainboard | at J17 | CR1220 cell with leads and a 2-way JST SH plug, keeps the clock running |
| mainboard | at U4 (AE1 in the schematic) | 2.4 GHz stick-on antenna on a coaxial lead with an MHF III (W.FL) plug. The author's is a Kyocera AVX W3F35X8W01-W150D1B0C |
| mainboard | SW4 | stays empty: short its pads to start the keyboard chip's boot loader |
| battery_contact | J1 | battery contacts GT-BTP30003-0460A-016A (LCSC C41378737) |
| display_adapter | J1 | panel connector FH34SRJ-32S-0.5SH(50) (Hirose); R2 and R5 stay empty |
| click_switch | SW1 | KMR221NGLFS (C&K) |

Also needed: the KeebDeck keypad, the LS060S2UD01 panel, the TPS48-P203-S trackpad module, a 22-way 0.5 mm flat cable, 127 mm long, through the hinge (the design uses Molex Premo-Flex 15166), three 8-way JST SH plugs with leads
and two BL-5C cells. The leads are soldered at the far end:

| Mainboard pin | J20, J21 to a battery contact board | J7 to the trackpad and the click switch board |
|---|---|---|
| 1 | cell + | +3V3 |
| 2 | cell + | SCL |
| 3 | GND | SDA |
| 4 | GND | click switch (CLICK pad) |
| 5 | charger input (5 V from USB) | not used |
| 6 | not used | data ready |
| 7 | not used | GND |
| 8 | not used | GND |

Solder the battery leads by the names on the boards and check their polarity with a meter before a cell goes in.

The flat cable reverses the order: pin n of J2 on the mainboard meets pin 23 - n of J2 on the display adapter.

Which chip pin goes where: [../docs/pinmap.md](../docs/pinmap.md). Debug connector: [../docs/debug_connector.md](../docs/debug_connector.md).

## 3D models

Models that came from the part makers' own download pages may not be passed on, so these parts show without a body until you add the maker's
file: RP2350 (Raspberry Pi), SJ-43615TS (Same Sky), ESP32-C3-MINI-1U (Espressif), FH34SRJ (Hirose), inductor AOTA-B201610S (Abracon), LTW-010DCG (Lite-On),
RV-3028-C7 (Micro Crystal), and three Texas Instruments packages (DPY0002A, RSE0010A, RWB0012A). Models of the KeebDeck keypad and of the battery contacts are included, and most KiCad library models. The rest come from KiCad's own 3D library, if it is installed.
