# Virtual notebook board (end-to-end simulation)

Runs the pico-mac firmware sources (`../src`, `../external/umac`) on a PC against a model of the notebook mainboard that is
**wired from the KiCad netlists**, and checks the firmware against the parts' datasheets.

**State: not kept up.** It was last built and run on 2026-12-03, with the Mac Plus version of the firmware (4 MB). With the sources as
published it does not build (tried 2026-12-26): `../src/video_ls060.c` now uses GPIO interrupt calls that the stand-in SDK in `include/`
does not have, and `CMakeLists.txt` here does not list the sources added since (`trackpad.c`, `kbd_dfu.c`, `kbd_i2c.c`, `wifi_link.c`,
`disc_overlay.c`, `menubar_battery.c`, `settings_service.c`). It also needs that version's `../incbin/umac-rom.h` and `../incbin/umac-disc.h`,
which this repository cannot include. The first step alone still works: `python sim/tools/gen_wiring.py <folder>` on the published
schematics gives 48 GPIOs and 13 checks, none failed. The models' own tests in `tests/` do not need the firmware.

`run_sim.py` and `tools/gen_wiring.py` take their tools from the environment: `UCRT64_BIN`, `KICAD_CLI`, `CMAKE`, `NINJA`, `PICO_SDK_PATH`, `PIOASM`.

```bash
python sim/run_sim.py
```

```bash
python sim/run_sim.py --scenario sim/scenarios/boot.txt --seconds 95 --out sim/out/boot
```

`--no-build` reuses the last build. `--no-video-pause` switches off the firmware's pause of the LCD during the ROM's memory test (35 s at most) so the
boot is visible (`scenarios/boot_timing.txt` snapshots every 0.5 s and notes wall and guest time for each). `--cable straight` flips the hinge cable (a deliberate miswiring: the panel
then sees nothing and the wiring checks fail). Exit code 0 means every expectation passed and no model reported
a failure.

## What happens

1. `tools/gen_wiring.py` exports the mainboard and lid-adapter netlists with `kicad-cli`, joins them through the
   hinge FFC (the motherboard connector is wired in reverse) and the panel FPC (adapter J1
   contact k = panel pin 33-k), follows series parts of 100 ohm or less, and resolves every device pin to the
   RP2350 GPIO that reaches it. Device pins are named from the parts' **datasheet pin tables** (`tools/pins_*.json`),
   not from the KiCad symbols. Output: `wiring.txt`, `wiring_report.md`, plus static checks (QSPI bus, PSRAM CE# on
   GPIO0, keyboard MCU on hub port 4, USB switch paths).
2. CMake + Ninja build `vboard.exe` with MSYS2 UCRT64 GCC: the firmware with `-Dmain=firmware_main`, the stand-in
   Pico SDK in `include/` (register blocks are host structs; every `*_hw` access goes through the simulator), the
   simulator in `hal/` and the device models in `models/`.
3. `vboard.exe` runs the firmware: core 0 on the main thread, core 1 on a second thread, PIO/DMA/device timing on a
   hardware thread in real time. A scenario (`scenarios/*.txt`) injects USB keyboard/mouse input, console lines,
   lid and card events, and takes panel snapshots.
4. `run_sim.py` writes `summary.md` (expectations + model failures + notes).

## Models

| Part | Model | Source of truth |
|---|---|---|
| RP2350 GPIO pads, SIO, IRQs, two cores | `hal/sim_gpio.c`, `hal/sim_core.c` | RP2350 datasheet behaviour |
| PIO (all instructions, side-set, autopull, FIFO join, dividers) + DMA (DREQ, chaining, IRQs) | `hal/sim_pio.c`, `hal/sim_dma.c` | RP2350 datasheet PIO / DMA chapters |
| QMI direct mode, ISSI IS66WVS16M8FBLL PSRAM (ID 9Dh/5Dh, QPI, timing checks) | `hal/sim_periph.c` | ISSI rev A 01/16/2025 |
| Sharp LS060S2UD01 panel (bus, all commands, 8 pixel formats, rotation, ACK/OVSYNC, AC timing) | `models/panel_ls060.c` | LS060S2UD01 spec LCP-1310002 |
| TI TLV320AIC3100 codec (register file, clock tree, I2S decode to WAV, headset INT) | `models/codec_aic3100.c` | SLAS667C |
| TS3USB221A switches -> CH334F hub -> STM32F042 keyboard (port 4), optional USB mouse | `hal/sim_tusb.c` + wiring | TS3USB221A SCDS277C truth table |
| I2C bus routing (pins, pull-ups) | `hal/sim_periph.c` | netlist |

## Outputs (per run folder)

`uart.log` (firmware console), `sim.log`, `report.json`, `summary.md`, `wiring.txt`, `wiring_report.md`,
`frames/*.png` (panel images, physical 600x800 orientation; `<snapshot>.png` and `last_host_view.png` in the
host's 800x600 view), `audio.wav` / `audio_raw.wav` (what the codec received), `codec_regs.log`.

## Known limits

- Not cycle-accurate for the CPU: the 68k emulator and firmware run at PC speed with real time stamps. PIO, DMA,
  I2S and panel timing are cycle-modelled; bit-banged SIO timing is host-timed and only indicative.
- USB is modelled at the transaction level (no packets); USB device role, MSC storage and SD are not modelled.
- The clock chip, the Wi-Fi modem, the trackpad and the keyboard's I2C side have no models.
- Panel ACK: the model follows the eval board's observed behaviour (ACK reads high with CSB high when idle),
  not the literal datasheet Table 10-4 row, see `LS060_ACK_HW_OBSERVED` in `models/panel_ls060.c`.

## Unit tests of the models

`tests/build_test_pio.sh`, `tests/build_test_panel.sh`, `tests/build_test_codec.sh` (each builds and runs a
stand-alone test with stubs).
