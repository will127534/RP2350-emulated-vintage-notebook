# Assembly

Which leads go where, what to check before the cells go in, and an order for putting the notebook together. The order was worked out from the design files and
the photos of one build; it was not recorded step by step.

A cover: lid back. B cover: display frame. C cover: keyboard deck. D cover: bottom.

Before you start: [parts you fit yourself](../hardware/README.md#parts-you-fit-yourself), [screws and magnets](../case/README.md#screws-and-other-parts), [printing](../case/README.md#printing).

**Test the mainboard on the bench first**, on a current-limited supply: [bringup.md](bringup.md).

## Safety

- The two BL-5C cells are lithium-ion. A reversed or shorted cell can burn. Fit them last, after the polarity check below.
- The Mac firmware warns below 3.3 V but never switches the notebook off, so an empty cell is only protected by the circuit inside the cell itself. Whether
  BL-5C cells have one was not checked in this project. Buy cells from a source you trust.
- Do not leave the first charge alone: the end of a charge, the temperature cut-off and the heat of the chargers were never fully measured
  ([verification.md](verification.md#not-tested)).

## 1. Solder the small parts

Mainboard: PSRAM U3 and headset jack J4, if your assembler did not fit them. Leave SW4 empty. Display adapter: panel connector J1. Click switch board: SW1.
Battery contact boards: contact block J1.

Test each battery contact board before any cell is near it: 5 V on pad 5 (VIN) against GND, then measure from the pad of RT1 that is away from the board end
to GND. About 0.48 V at 25 degrees C is right. Far above 1.2 V means the thermistor or its track is open; the charger then will not charge.

## 2. Make the leads

All plugs are JST SH. Pin numbers are those of the mainboard socket. Pin 1 of each battery socket and of the clock cell socket has a **+** beside it on the board.

### Battery, two of them

![Battery contact board with its three-wire lead](images/build_battery_leads.jpg)

J20 `BAT R` and J21 `BAT L`, 8-way. The pads on the contact board have the same numbers as the plug pins. All eight numbers and their names are printed on
the back of the board; the component side shows 1 to 4 and 8.

| Plug pin | Contact board pad | Name on the board | |
|---|---|---|---|
| 1, 2 | 1, 2 | VBAT | cell +. The two pins are joined on both boards |
| 3, 4 | 3, 4 | GND | joined on both boards |
| 5 | 5 | VIN | 5 V from USB to the charger |
| 6, 7, 8 | leave open | BSI, CHG, not connected | not used on the mainboard |

Use thin wire: 28 AWG with insulation of 0.6 mm outside diameter, because the left lead passes the ESP32 module in a low gap. Right lead about 75 mm, left
lead about 100 mm. The build in the photo uses three wires: red VBAT, black GND, orange VIN. Two wires each for VBAT and GND are better, because the whole
notebook's current goes through them.

### Trackpad

![Trackpad module, and the printed carrier with the module, the click switch board and the lead](images/build_trackpad.jpg)

J7 `TRACKPAD`, 8-way. Seen from the back with the notch up, the module's pads read IO4, IO5, GND, 3V3, IO1, IO2, IO3 from the notch.

| Plug pin | Signal | Goes to |
|---|---|---|
| 1 | +3V3 | module 3V3 |
| 2 | SCL | module IO1 |
| 3 | SDA | module IO2 |
| 4 | click | click switch board, CLICK |
| 5 | | leave open |
| 6 | data ready | module IO5 |
| 7, 8 | GND | module GND, and GND of the click switch board |

Prepare the plug with seven loose wires now. They are soldered in step 5, when module and click switch board sit in the carrier.

### Speakers and clock cell

- Speakers: J5 and J6, two pads each on the keypad side of the mainboard, marked + and -. Solder each lead to the pad on its own side, so that the leads do
  not cross, and the same colour to the same mark on both speakers. Both speakers must be wired the same way round.
- Clock cell (CR1220 with leads): J17 `RTC BAT`, pin 1 is +.

## 3. Check polarity

The contact block has three springs and no marks. The spring at the end of the board with hole H2 and RT1 is + (VBAT). The middle one is BSI. The spring next
to lead pads 1 to 4 is - (GND). Lead pad 1 is +, although the spring nearest to it is -.

Plug each lead into the mainboard. No cell in, nothing powered. With a meter:

1. Continuity from the + spring to the pin of J20 or J21 beside the + mark on the mainboard.
2. Continuity from the - spring to pin 3 of that socket.
3. No continuity between the + spring and the - spring.
4. No continuity from pin 5 (VIN) to either outer spring. A VIN wire on a VBAT pad would put 5 V from USB straight on the cell.
5. Hold a cell next to the bay and compare the + and - marks on its label with the springs that will touch them.
6. Do this for both bays. Both contact boards lie the same way round, so both cells go in the same way round. The bays are not mirror images.
7. Clock cell: set the meter to volts. About 3 V between the two pins of its plug, with + on the pin that meets the + mark at J17.

## 4. Prepare the printed parts

- Remove the support: from the four nut pockets of the A cover, from the module pocket and round the latch arm of the trackpad carrier, and from the hinge
  pockets and the cable notch of the C cover.
- The screws cut their own thread into 1.85 mm holes in the B and C covers. Try one before you trust them all, and stop turning when the head is down. Screws
  that go through a part need a free 2.4 mm hole: ream it if the print came out tight.
- Magnets: [case/README.md](../case/README.md#screws-and-other-parts). Fit the six in the C cover first, all the same way up. Then hold each B cover block
  over the deck above its partner: the face that is pulled to the deck goes into the slot first. The lid sensor's two blocks go in as they stick together.

## 5. Trackpad

1. Put the module into the pocket of `trackpad_carrier`, its notch at the key in the pocket, and stick it down with thin double-sided film (0.13 mm).
2. Lay the glass, or the printed stand-in, into the deepest pocket of the `bonding_nest`, touch side down, against the rear wall.
3. Put the same film on the sensing face of the module, without bubbles. For the printed stand-in use removable film.
4. Turn the carrier over, module side down. Slide it against the nest's rear wall before the film touches the glass, then lower it and press on the plate
   over the module. Do not press on the chip, the pegs or the thin bars at the rear.
5. Click switch board: its two holes over the two pegs, switch facing you. Slide the edge with the CLICK pad under the two lips, then press the edge with the
   GND pad down until the hook snaps.
6. Solder the seven wires.

The pad moves freely until the D cover is on: the switch rests on a raised pad inside that cover. Do not judge the click before.

## 6. Base

| C cover from inside, keypad in place | Mainboard, keypad side: contact sheet and speakers |
|---|---|
| ![C cover with the keypad lying in it](images/build_c_cover.jpg) | ![Mainboard with the KeebDeck contact sheet and both speakers](images/build_mainboard_top.jpg) |

The C cover lies upside down. The speakers hang on the mainboard by their leads, so board and speakers go in together.

1. Stick the KeebDeck contact sheet (the white sheet with the dome contacts) on the keypad side of the mainboard, over its pads. Its adhesive tabs hold it.
2. Lay the keypad into the C cover. Check that every key moves.
3. Press the speakers into their pockets, foam ring first. They sound through ducts in the side walls, so the ring has to seal.
4. Lay the mainboard in, keypad side down, and fix it with 2 x ISO 7380 M2x4. No wire may lie between board and keypad. Check the keys again.
5. Screw the trackpad carrier in: 2 x DIN 965 M2x6 into the C cover. Tighten until snug only, the thread there is under 2 mm long. Plug its lead into J7.
6. Put the slider of the power switch in from below, its fork over the switch lever.
7. Put `cable_guide_base` into its pocket at the rear of the C cover.
8. Battery contact boards: parts towards the deck, springs pointing into the bay, 2 x ISO 7380 M2x4 each. `BAT R` (J20) is for the bay on the user's right,
   which is on your left while the base lies upside down. Plug the leads in. **No cells yet.**

## 7. Lid

The B cover lies face down.

1. Stick the panel to the lip of the B cover with acrylic transfer tape (3M 468MP), cut 1.2 to 1.3 mm wide, on its dark border only. Tape on the picture area
   would show.
2. Lay insulating film (polyimide, 0.1 mm) on the back of the panel where the adapter will lie. Connect the panel's flat cable to J1 of the adapter now: the
   latch cannot be reached once the A cover is on.
3. Hinge cable: 22-way, 0.5 mm pitch, 127 mm long (the design uses Molex Premo-Flex 15166). Push one end into J2 of the adapter. The adapter sits to one side
   of the hinge notch, so fold the cable twice at 45 degrees to bring it across, and take up the spare length, about 14 mm, in a flat Z-fold between the folds.
4. Put `cable_guide_lid` into the notch at the hinge edge of the B cover and lead the cable over it and out through the notch.
5. A cover on: the two holes of the adapter go over the two pins inside the A cover. Then 11 x DIN 965 M2x4.
6. Hinges: each leaf lies in its opening of the B cover, on the A cover. Put an M2 nut into each of the four pockets on the outside of the A cover and screw
   the leaves to them from inside (4 x M2x4).

The two connectors of the hinge cable are numbered in opposite directions: pin n of J2 on the mainboard meets pin 23 - n on the adapter. Nothing has to be crossed.

## 8. Join lid and base

1. Lay the hinge cable over `cable_guide_base` and push it into J2 `LCD` on the mainboard. Close the latch.
2. Drop the 4 steel standoffs through the 5 mm holes at the rear of the mainboard into the counterbores of the C cover.
3. D cover, inside face: screw the 2 nylon standoffs on (DIN 965 M2x4 from outside). Stick the clock cell into the front corner of the trackpad cavity, beside
   the raised pad, and tape its lead flat; it needs about 110 mm to reach J17 and a loop to lift the cover later. Stick the antenna to the inside of the D
   cover as well; its place is not in the design files.
4. Plug the clock cell into J17 `RTC BAT` and the antenna into the ESP32 module.
5. D cover on. **Bottom screws first (9 x DIN 965 M2x4), then the 4 hinge screws (M2x5) from above through the hinge leaves**: the leaves have a little
   play that takes up the tolerance.
6. Open and close the lid slowly and watch the cable through the notch at the rear. It must roll over the two guides and never fold. In the model it keeps
   the guides' 3 mm radius up to about 133 degrees of opening.

## 9. Before the cells go in

1. Run it from USB, or from a supply at a battery plug, as in [bringup.md](bringup.md).
2. Trackpad click, all keys, both speakers, lid closed and open.
3. Switch off, insert one cell, switch on and start the Macintosh. Its menu bar shows both cell voltages. Then the other cell.
4. Battery doors: hook the two hooks at the door's outer edge into the slots in the side wall, swing the door shut and press its inner edge until it snaps.
5. Stick the four feet into the round recesses on the bottom.
