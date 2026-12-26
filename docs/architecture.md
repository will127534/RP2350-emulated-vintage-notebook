# How it works

Block diagrams of the hardware, then flow charts of the firmware.

- Hardware: [whole notebook](#the-whole-notebook), [power](#power), [USB](#usb)
- Firmware: [power-on](#power-on-mac-or-pc), [flash layout](#flash-layout), [Mac](#mac-emulator), [PC](#pc-emulator), [Mac on the internet](#the-mac-on-the-internet), [build](#build)

## The whole notebook

![Block diagram of the notebook](images/system_diagram.png)

Besides I2C, the trackpad has an interrupt line and a line for its click switch to the RP2350. Every GPIO: [pinmap.md](pinmap.md).

## Power

Into VSYS, the system rail:

```mermaid
flowchart LR
    A[USB-C port A] --> U63["U63 AP22653<br>current limit"] --> CHG((CHG_VBUS))
    CHG --> CL["BQ24040 charger,<br>left battery board"] --> BL[Left BL-5C] --> D2["U54, U56<br>ideal diodes"] --> VSYS((VSYS))
    CHG --> D1["U57, U58<br>ideal diodes"] --> VSYS
    CHG --> CR["BQ24040 charger,<br>right battery board"] --> BR[Right BL-5C] --> D3["U55, U61<br>ideal diodes"] --> VSYS
```

Out of VSYS:

```mermaid
flowchart LR
    VSYS((VSYS)) --> U53["U53 TPS631000<br>buck-boost"] --> V33((+3V3))
    SW[Power switch] -.->|enable| U53
    V33 --> LOAD["RP2350, ESP32, display,<br>keyboard, SD card, clock"]
    V33 --> U6["U6 LP5912"] --> C18[1.8 V, codec core]
    V33 --> U11["U11 AP3032"] --> KBL[Keypad backlight]
    VSYS --> U59["U59 TPS61023<br>boost"] --> V5((+5V_HOST))
    HE[USB_HOST_EN] -.->|enable| U59
    V5 --> U68["U68 AP22653"] --> PB[USB-C port B]
    V5 --> U69["U69 AP22653"] --> PC[USB-C port C]
    V5 --> U64["U64 AP22652"] --> PA[USB-C port A]
```

- With USB plugged in, VSYS is above both cells, so the cells only charge. On battery the higher cell supplies the notebook.
- After the switch opens, a capacitor keeps the 3.3 V on for about a second (1.1 to 1.4 s in the model, not measured), so the firmware can shut down in order.
- U64 turns port A into an output when a device is plugged in. U63 is then off, so the notebook does not charge from itself.
- The clock has its own small cell.

## USB

One pin of the RP2350, `USB_HOST_EN`, moves both USB switches (U65, U66).

Low, the notebook is a USB device:

```mermaid
flowchart LR
    M1[RP2350] --- S1[U65] --- S2[U66] --- A1[Port A]
```

High, the notebook is the host:

```mermaid
flowchart LR
    M2[RP2350] --- S3[U65] --- H[CH334F hub]
    H ---|1| S4[U66] --- A2[Port A]
    H ---|2| B2[Port B]
    H ---|3| C2[Port C]
    H ---|4| K2[Keyboard controller]
```

Low is the state after power-on or a cold reset, so the RP2350's USB boot loader then answers on port A. U60 (TUSB320) tells the firmware if a device is
plugged into port A.

## Power-on: Mac or PC

```mermaid
flowchart TD
    R([Reset]) --> C["Boot ROM starts the chooser<br>(flash FE0000)"]
    C --> Q{"Request in the<br>watchdog's registers?"}
    Q -->|no| MENU["Menu: Macintosh or Windows"]
    MENU --> K{"Key pressed?"}
    K -->|"nothing for 5 s"| MAC[Macintosh]
    K -->|"arrows, Return"| SEL[Chosen machine]
    MAC --> W["Write the request,<br>watchdog reset"]
    SEL --> W
    W --> R
    Q -->|Mac| JM["Jump to the Mac firmware"]
    Q -->|PC| MAP["Map the PC's flash<br>to the start address"] --> JP["Jump to the PC firmware"]
```

Holding **M** (Macintosh) or **P** (PC) while switching on starts that machine without the menu; the chart leaves this shortcut out. In the menu
itself, M, P, 1 and 2 start a machine at once. All keys: [chooser](../firmware/x86/board/chooser/README.md#use).

The second reset gives the chosen firmware a chip in its reset state. Neither firmware knows that the chooser exists.

## Flash layout

16 MB. The PC sits inside the empty part of the Mac's start-up disk image. The Mac never writes to its flash disk, so both can share it.

| Offset | What |
|---|---|
| `000000` to `FBFE08` | Mac firmware, ROM and start-up disk |
| `4C4000` to `F33000` | inside that disk's free blocks: PC firmware, floppy and hard disk images |
| `FE0000` | chooser |
| `FFE000` | where each machine starts |
| `FFF000` | a log of the choices |

`dual.py` works out the PC's place at every build, so these numbers can move. They are those of the author's build of 2026-12-25.

## Mac emulator

```mermaid
flowchart LR
    subgraph c1[Core 1]
        CPU["68000<br>(Musashi)"] --- HW["PowerBook 100 hardware<br>VIA, SCC, sound chip, power manager, disk driver"]
    end
    subgraph c0[Core 0]
        VID[Picture to the panel]
        AUD[Sound to the codec]
        INP["Keyboard, trackpad,<br>USB, Bluetooth mouse"]
        SDC[Disk images on the SD card]
        NET[Link to the modem]
        PWR["Battery, clock, lid,<br>power switch"]
    end
    RAM[("PSRAM<br>8 MB of Mac memory")]
    CPU --- RAM
    HW --> VID
    HW --> AUD
    INP --> HW
    HW <--> SDC
    HW <--> NET
    PWR --> HW
```

## PC emulator

```mermaid
flowchart LR
    subgraph c1[Core 1]
        CPU["386 core, C with a<br>Thumb-2 fast path"] --- FPU[387]
        CPU --- DEV["VGA registers, timer,<br>interrupt controller, BIOS"]
        SDC["Drive C: on the SD card,<br>or in flash without a card"]
    end
    subgraph c0[Core 0]
        VID["VGA picture turned<br>into black and white"]
        SND["Sound Blaster<br>and AdLib mixing"]
        INP["Keyboard, trackpad,<br>USB, Bluetooth mouse"]
        NET["COM port to the modem"]
    end
    RAM[("PSRAM<br>PC memory, video memory")]
    CPU --- RAM
    DEV --> VID
    DEV --> SND
    INP --> DEV
    DEV <--> SDC
    DEV <--> NET
```

## The Mac on the internet

```mermaid
flowchart TD
    subgraph mac[Emulated Mac]
        WEB[MacWeb] --> TCP[MacTCP] --> PPP[MacPPP] --> SCC["Modem port<br>(emulated SCC)"]
    end
    SCC --> UART["RP2350 UART<br>460800 baud, RTS/CTS"]
    subgraph esp[ESP32-C3]
        MODEM["Hayes modem<br>and PPP"] --> NAT[NAT and DNS relay]
        MODEM --> PROXY["Web proxy: simpler pages,<br>pictures as black-and-white bitmaps"]
        SETUP["Setup page<br>http://10.0.5.1/"]
    end
    UART --> MODEM
    MODEM --> SETUP
    NAT --> WIFI([Wi-Fi])
    PROXY --> WIFI
```

## Build

```mermaid
flowchart TD
    ROM[/"PowerBook 100 ROM<br>(yours)"/] --> INC[mk_pb100_incbin.py]
    DSK[/"System 7.1 disk image<br>(yours)"/] --> INC
    INC --> MB["Mac build<br>(CMake)"] --> ME[firmware.elf]
    VB[/"vgabios.bin<br>(SeaBIOS)"/] --> PB[build.py]
    DOS[/"MS-DOS 6.22 disks<br>(yours)"/] --> MM[make_msdos.py]
    MM --> FD[fdd0.img] --> PB
    MM --> HD[harddisk.img] --> MK[mkhd.py] --> PB
    PB --> PE[pcboot_ram.elf]
    CH[chooser.c] --> DB[dual.py build] --> CE[chooser.elf]
    ME --> DM[dual.py make]
    PE --> DM
    CE --> DM
    DM --> BIN["dual.bin, 16 MB"] -->|OpenOCD| CHIP([RP2350 flash])
```

The commands are in [firmware/README.md](../firmware/README.md).
