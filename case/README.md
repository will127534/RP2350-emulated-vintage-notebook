# Case

The whole case is 3D printed. Every part comes three ways:

- `step/`: solid models, to change or to build on
- `stl/`: meshes, already turned to lie on the build plate (except `trackpad_glass.stl`, which is the glass in its place in the case)
- `3mf/`: Bambu Studio projects with printer settings and support

| | |
|---|---|
| ![The notebook, open](../docs/images/notebook_open.jpg) | ![The notebook from behind](../docs/images/notebook_rear.jpg) |

All pictures here are renders of the design files.

| Exploded view | Bottom |
|---|---|
| ![Exploded view](../docs/images/case_exploded.jpg) | ![Bottom, with the two battery doors](../docs/images/case_bottom.jpg) |

From top to bottom: `a_cover` and `b_cover` with the display between them, `trackpad_glass`, `c_cover`, main board and `trackpad_carrier`, `d_cover`,
the two battery doors. Hinges, cells, cables and screws are left out.

| Part | What it is |
|---|---|
| `a_cover` | lid back |
| `b_cover` | display frame |
| `c_cover` | keyboard deck |
| `d_cover` | bottom |
| `battery_door_left`, `battery_door_right` | doors of the two battery bays |
| `trackpad_carrier` | holds the trackpad module and bends when you click |
| `trackpad_glass` | the trackpad's glass: 52 x 42 x 1.0 mm with round corners, to have cut. `stl/trackpad_glass_printed.stl` and the 3MF are a printed stand-in, 0.05 mm smaller a side |
| `switch_cap` | slider of the power switch |
| `cable_guide_base`, `cable_guide_lid` | hold the flat cable at the hinge |
| `bonding_nest` | a jig for gluing, not part of the notebook |

`small_parts.3mf` holds the power switch slider and both cable guide parts; `battery_doors.3mf` holds both doors.

## Printing

PLA, 0.4 mm nozzle, Arachne walls.

| Parts | Printer the project is set up for | Layer | Support |
|---|---|---|---|
| A, B, C covers | Bambu Lab P3C | 0.12 mm | A and C: support from the build plate, its top layers in Bambu Support for PLA (second slot); B: none |
| all others | Bambu Lab H3C | 0.20 mm | trackpad carrier: Support for PLA in the second slot; small parts: brim, no support |

The C cover project has three settings you must keep: support on the build plate only, so none ends up in the speaker ducts; wall transition angle 50 degrees;
and from 1.6 to 3.3 mm height (the grid between the keys) 16 walls, inner line width 0.38 mm and 30 % infill overlap. Without them the grid gets holes.

## Screws and other parts

| Where | What | Number |
|---|---|---|
| lid back | DIN 965 M2x4 countersunk | 11 |
| hinges to the lid | DIN 965 M2x4 and DIN 934 M2 nut | 4 and 4 |
| hinges to the base | DIN 965 M2x5 | 4 |
| under the hinges | M2 hexagon standoff 6 mm long, steel, female thread right through, 4 mm across flats | 4 |
| under the board | M2 hexagon standoff 4 mm long, nylon, female thread right through, 4 mm across flats | 2 |
| bottom cover | DIN 965 M2x4 | 9 |
| trackpad carrier | DIN 965 M2x6, into the C cover | 2 |
| mainboard, battery contact boards | ISO 7380 M2x4 | 2 and 4 |
| hinge | Sugatsune HG-MF08 (McMaster-Carr 1467A101) | 2 |
| feet | 3M SJ5302 | 4 |

In all: DIN 965 M2x4 24, M2x5 4, M2x6 2; DIN 934 M2 nut 4; ISO 7380 M2x4 6. The counts are from the case model.

Magnets: 14 blocks of 9.8 x 4.7 x 1.88 mm (sold as 10 x 5 x 2). Six close the lid from the C cover, six from the B cover. Two more, stacked, go into the
single slot of the B cover beside the left hinge opening: they work the lid sensor.

- B cover: press each block into its slot. Ribs hold it, and the A cover closes over it.
- C cover: put the block's front edge under the lip first, then press its rear edge down until the arm clicks. The arm hangs on a thin strip that breaks at
  the first push. To take a block out, push the arm back with a small screwdriver.

## Status

The B and C covers and the battery doors here are the newest versions, and all of them have been printed. Print the C cover and the doors from the same release: the doors have
pockets for the screw heads of the contact boards, and these moved 0.3 mm.

The 3MF projects of the A, B and C covers are saved unsliced. Slice them and look at the preview before you print.
