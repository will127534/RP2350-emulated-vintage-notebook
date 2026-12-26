# First power-on, programming and debugging

For a freshly assembled mainboard. The numbers are what the author's boards measured; yours should be close.

Wire a debug probe first: [debug connector](debug_connector.md). A Raspberry Pi Debug Probe covers the RP2350: pins 7 and 8 (serial), 11 and 12 (debug),
6 and 10 (GND). The ESP32 needs a 3.3 V serial adapter on pins 2 and 3 and a wire that can pull pin 1 to GND.

![The notebook on a Raspberry Pi Debug Probe and a Raspberry Pi 5](images/bench_debug.jpg)

## 1. First power, without cells

Use a bench supply at a battery plug (J20 or J21: pins 1 and 2 are +, pins 3 and 4 GND), set to 3.8 V. Limit the current to about 750 mA. A limit of 450 mA
tripped here as soon as a USB device was plugged in.

1. Slide switch off: no current that a bench supply can show (1 to 2 uA by calculation, not measured).
2. Slide switch on. With a small test program at 150 MHz the board drew 35 mA; the current of a board with an empty flash was not noted.
3. Measure the 3.3 V supply at a Qwiic socket, pin 2 against pin 1. Here it was 3.317 V, read through the keyboard chip's internal reference.
4. Connect USB-C port A to a computer. With an empty flash the RP2350 shows up as its USB boot loader (`2e8a:000f`). If it does, the chip, its crystal and
   port A work.

Stop if the current is much higher or 3.3 V is missing.

## 2. Programming order

### RP2350

Build `dual.bin` as [firmware/README.md](../firmware/README.md) says, then through pins 9 to 12 of the debug connector:

```sh
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" \
  -c "init; cold_reset; program build/dual/dual.bin 0x10000000 verify; cold_reset; shutdown"
```

The whole 16 MB takes four to five minutes. It needs an OpenOCD with `target/rp2350.cfg`, which defines `cold_reset`.

**Use `cold_reset`, never `reset run`.** A plain debugger reset leaves the flash and PSRAM controller as it was. If it comes in the middle of a PSRAM transfer,
the boot ROM can no longer read the flash, and the board looks dead until a cold reset or a power cycle. To restart a running notebook from the probe:

```sh
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "init; cold_reset; shutdown"
```

Without a probe: `picotool load -v -x` over USB boot on port A also wrote and verified the firmware here, a little slower.

### Keyboard chip (STM32F042)

Nothing to do by hand. A new chip sits in its ROM boot loader and shows up on USB behind the hub as `0483:df11`. The Mac firmware sees that at start, writes the
keyboard firmware it carries (`firmware/pico-mac/include/kbd_fw.h`), reads it back and starts it. The first load needed four tries on one board and one on the other.

- **Until that has happened the I2C bus is blocked.** The empty chip's boot loader answers at address 0x3E and holds the clock line, so the codec, clock and trackpad seem dead.
- To load another keyboard firmware later, put it into `kbd_fw.h`, build the Mac firmware again and get the chip back into its boot loader: short the
  `KB BOOT` pads (SW4) and press `RESET` (SW3). SW3 resets the RP2350 too. Holding **Esc** while switching on is meant to do the same; the notes on that
  disagree, so count on the pads.
- The chip's own debug pins (connector pins 4 and 5) only work in the boot loader. Once the keyboard firmware runs they are two key columns.

### Wi-Fi modem (ESP32-C3)

Build it as [firmware/README.md](../firmware/README.md#wi-fi-modem) says. The ESP32 goes into download mode when its GPIO9 (connector pin 1) is low while its
enable pin rises. The enable pin is not on the connector: RP2350 GPIO2 drives it, and both firmwares switch it on at start. So, with the RP2350 already programmed:

1. Pull pin 1 to GND.
2. Reset the RP2350 (`RESET`, or `cold_reset` from the probe) and let the Mac or the PC start. The ESP32 is then in download mode.
3. Write the three files:

```sh
cd firmware/wifi_modem/idf/build_notebook
esptool --chip esp32c3 -p <port> -b 460800 --before no-reset --after no-reset write-flash --flash-mode dio --flash-freq 40m --flash-size 4MB \
  0x0 bootloader/bootloader.bin 0x8000 partition_table/partition-table.bin 0x10000 wifi_modem.bin
```

4. Release pin 1 and reset the RP2350 again. The ESP32's start messages come on pin 3 at 115200 baud.

Steps 1, 2 and 4 were tried on the author's notebook, with a restart from the probe and esptool's `flash-id` in place of the write.

Do not erase the whole flash on a notebook in use: the saved Wi-Fi network is at 0x9000.

With an RP2350 that has no firmware yet, or to switch the ESP32 without restarting the notebook, set GPIO2 through the RP2350's debug port (OpenOCD, memory
access port of core 0):

```
write_memory 0x40028014 32 5       ;# GPIO2: function SIO
write_memory 0x4003800c 32 0x52    ;# GPIO2 pad: output on
write_memory 0xd0000038 32 4       ;# GPIO2: output enable
write_memory 0xd0000020 32 4       ;# low: ESP32 off  (0xd0000018: high, ESP32 on)
```

`firmware/wifi_modem/idf/flash_from_pi.sh` is the author's script for that way; it expects the author's test computer.

## 3. First start

1. Panel connected **before** power. A panel plugged into a running board stays blank until the RP2350 is reset.
2. An SD card is optional. The Mac's start-up disk is in the flash.
3. Switch on. The menu shows a Macintosh and a PC. After five seconds without a key the Macintosh starts.
4. In the Mac, the Notebook program sets Wi-Fi, the Bluetooth mouse and the keypad light. On the PC, `NOTEBOOK.EXE` sets Wi-Fi and the mouse once you have built it
   (`firmware/x86/setupapp`). The PC types `win /3` at its first prompt by itself; press a key before that to stay in DOS.

## 4. Debugging

- **Console:** the Mac firmware talks on connector pins 7 and 8, 115200 baud. The PC firmware has no console; its state is read from memory through the probe
  (`firmware/x86/board/pc.py`, one of the author's tools: [what it needs](../firmware/DEVELOPMENT.md)).
- **Modem console:** connector pins 2 and 3, 115200 baud.
- **I2C addresses:** 0x18 codec, 0x52 clock, 0x74 trackpad, 0x42 keyboard chip. A Qwiic socket gives you the bus.
- **Trackpad "data ready"** is active high, although the net is called `TP_INT_N`.
- `USB_HOST_EN` keeps its level through a debugger reset until the firmware sets it again. The ESP32's enable pin is expected to do the same (not checked).
- The author's test scripts: [firmware/DEVELOPMENT.md](../firmware/DEVELOPMENT.md).

## 5. Troubleshooting

| What you see | Cause | Do |
|---|---|---|
| Crashes within seconds, at a different place after every build | core voltage too low for 300 MHz | both firmwares set 1.20 V; check that your build has not gone back to 1.10 V |
| After a debugger reset the flash seems gone (ID `ffffff`), nothing starts | reset during a PSRAM transfer | `cold_reset`, or switch off and on |
| Codec, clock and trackpad do not answer on a new board | empty keyboard chip holds the I2C bus | start the Mac firmware once, so that it loads the keyboard firmware |
| Keyboard chip does not answer on its debug pins | its firmware runs and uses them as key columns | use its USB boot loader (`KB BOOT` pads and `RESET`) |
| Keypad light always at full brightness | stock keyboard firmware | use the keymap in `firmware/keyboard` |
| Panel blank although the notebook runs | panel plugged in while running, or a magnet at the lid sensor | reset the RP2350; take the magnet away |
| Picture upside down | panel mounted the other way round | `lcd_upside_down` in `firmware/pico-mac/src/video_ls060.c` |
| Notebook dead after flashing only a new chooser | the first flash sector still points to the old chooser | flash `vector.bin` as well: [chooser](../firmware/x86/board/chooser/README.md) |
| Mac gone after flashing a PC image at the start of the flash | a PC-only image overwrote the Mac | flash `dual.bin` again |
| Supply cuts out when a USB device is plugged in | current limit too low | 750 mA |
| Few Wi-Fi networks, weak signal | no antenna: -77 dBm without, -39 dBm with one here | plug the antenna in |
