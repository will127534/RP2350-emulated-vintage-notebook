# Wi-Fi modem and Bluetooth mouse (ESP32-C3)

The notebook's ESP32-C3 behaves like a telephone modem. The Mac or the PC dials, the ESP32 answers with PPP and passes the traffic on to Wi-Fi.
It is also the host of one Bluetooth LE mouse.

    program -> MacTCP -> MacPPP -> the Mac's modem port (emulated serial chip, channel A)
      -> RP2350 UART1, 460800 baud, RTS/CTS (pico-mac/src/wifi_link.c)
      -> ESP32-C3 (idf/main/main.cpp): Hayes commands, PPP, NAT, name relay -> Wi-Fi

The Mac is 10.0.5.2 and the ESP32 is 10.0.5.1. Any `ATD` command connects.

## Build and flash

ESP-IDF 5.5.7, target ESP32-C3 (set in `idf/sdkconfig.defaults`).

    cd idf
    idf.py -B build_notebook -D SDKCONFIG=build_notebook/sdkconfig build

On Windows `idf/build.ps1` builds this and a second variant, `build_bench`. It takes ESP-IDF from `IDF_PATH`.
`build_bench` (`-D BENCH=1`) puts the modem on UART0 with the console off, for a Mac emulated on another computer.

Flash `bootloader/bootloader.bin` at 0x0, `partition_table/partition-table.bin` at 0x8000 and `wifi_modem.bin` at 0x10000:
[how](../../docs/bringup.md#wi-fi-modem-esp32-c3).

- The saved Wi-Fi network and the mouse's keys are in NVS at 0x9000. Do not erase the whole flash.
- After a change to `sdkconfig.defaults` delete `build_*/sdkconfig`. An existing one wins over the defaults.
- `export.bat` of ESP-IDF refuses to run when `MSYSTEM` is set, as Git Bash sets it. `build.ps1` clears it.

## Using it

**Wi-Fi.** Open http://10.0.5.1/ in MacWeb (also http://wifi/), choose a network and type its password.
The Notebook program does the same without a browser. While there is no Wi-Fi, every name leads to that page.
The password goes into the ESP32's own flash. It is never printed or logged, and the page answers only the Mac's side of the link.
After a restart the ESP32 joins the saved network by itself.

**Bluetooth mouse.** In the Notebook program, section "Bluetooth mouse": put the mouse in pairing mode, Find (about 6 s), choose it, Pair.
There is no code to type. Find lists only HID devices that are in pairing mode and do not say they are keyboards.
One mouse at a time: pairing another replaces it. A mouse that has dropped its keys is not paired again silently: the program then
says "This mouse needs pairing again".
Bluetooth starts only when a mouse is paired or at the first Find. It costs about 46 KB of the ESP32's memory.

`http://10.0.5.1/log` shows the last events. `http://10.0.5.1/test` shows a test picture.

## What the modem does to web pages

MacWeb knows HTTP 1.0, HTML 2 and black-and-white X-Bitmaps. The PowerBook 100 has no Color QuickDraw. So for every request to port 80:

- `proxy.cpp` steers the connection to the ESP32, which fetches the page itself.
- Scripts, style sheets, SVG and comments are left out. UTF-8 characters become plain ones.
  A table inside another, or one about as wide as the window, becomes running text.
- Picture links get `?.xbm` added, because MacWeb goes by the name. Pictures wider than 560 dots are made to fit.
- `image.cpp` turns GIF (first frame), JPEG (baseline and progressive, brightness only) and PNG (not interlaced) into dithered X-Bitmaps.
  A picture that cannot be fetched or decoded becomes a small crossed box.
- A progressive JPEG or an interlaced GIF gives its rows out of order. It is decoded in bands and the file is fetched once for each band,
  so the memory needed goes with the band and not with the picture.
- FrogFind's small pictures are asked for at its larger size.
- A client that asks with HTTP/1.1 (MicroWeb and mTCP in DOS on the PC side) gets a `Content-Length` or chunked reply,
  and pictures as the site sent them.

Connections to port 443 are carried inside TLS by `tls.cpp`. The Mac program talks in the clear; the ESP32 adds the encryption
and checks the site's certificate. MacWeb itself cannot open https addresses.

The ESP32 asks `pool.ntp.org` for the time.

## The pause after each frame

The Mac lost the second of any two PPP frames that reached it back to back. Each loss cost a TCP wait of more than a second.
The emulated serial chip hands over the next byte the moment one is read, so MacPPP never got in between two frames.
`pico-mac/src/wifi_link.c` therefore waits 40 ms (`wifi_link_frame_gap_us`) after every complete frame. 3, 8 and 20 ms still lost frames.
Measured on the notebook in December 2026, with the Mac Plus version of the firmware, on one FrogFind article of 45 KB with two pictures:
45.6 s before, 24.5 s with the pause.
The modem also limits the Mac's TCP segments to 536 bytes, because MacPPP dropped longer frames.

## Console and control link

Console on the ESP32's UART0, 115200 baud (notebook build only):

| Command | Does |
|---|---|
| `w?` | Wi-Fi state |
| `bs`, `b?`, `bp <n>`, `bf` | Bluetooth: find, show, pair entry n, forget |
| `mm <dx> <dy> <buttons> [times]` | pretend mouse reports |
| `mem` | free memory |
| `tw`, `td` | record and print TCP packets to and from the Mac |
| `tc <bytes>` | limit the window the Mac offers; 0 = off |
| `tp <host>` | TLS test without the Mac |

On the link to the RP2350 the byte 0x10 is an escape: `10 10` is a data byte 0x10 and `10 02 <length> <payload>` is a control frame.
Frames in: `S` status, `C` scan, `J` join, `F` forget, `B s|c|p <n>|f` for Bluetooth.
Frames out: `s` Wi-Fi status, `c` found networks, `b` Bluetooth status, `d` found mice, `m` buttons and movement.
The Mac reaches them through trap $AFF1 (`pico-mac/src/settings_service.c`).

## Limits

- Interlaced PNG, WebP and SVG pictures give a crossed box.
- One Bluetooth device, a mouse; no keyboards, no wheel, no Bluetooth Classic.
- The ESP32 is powered whenever the notebook is on.
- Not tested: Telnet, Ping, sessions longer than about 15 minutes.

## Files

| File | What it is |
|---|---|
| `idf/main/main.cpp` | modem, PPP, name relay, setup pages, control frames, console |
| `idf/main/proxy.cpp`, `image.cpp` | page filter and picture conversion |
| `idf/main/tls.cpp` | TLS carrier for port 443 |
| `idf/main/ble.cpp`, `hidmap.h` | Bluetooth mouse |
| `idf/main/wifi.cpp`, `net.cpp` | Wi-Fi station, sockets |
| `patch_macweb.py <disk image>` | MacWeb 2.0c+: draws a picture once when complete, and the arrow keys scroll |
| `patch_serial.py`, `build_network_disk.py` | for the older Mac Plus disk with System 7.0.1; they need files that are not in this repository |

`bench/` holds the author's test tools, for the modem and for much else (sound, keyboard, SD card, clock chip, speed).
Most need the author's test computer, and many hold memory addresses of one firmware build:
see [../DEVELOPMENT.md](../DEVELOPMENT.md) before running any.
Two run anywhere with g++, from this folder:

    g++ -std=c++17 -I idf/main -o hidtest bench/host/hidtest.cpp && ./hidtest       # mouse report maps: prints "hidmap: all good"
    mkdir t && cp bench/host/*.h bench/host/imgtest.cpp idf/main/image.cpp idf/main/image.h t/
    g++ -O2 -I t -o imgtest t/imgtest.cpp                                           # picture converter: imgtest <picture> <out.xbm>
