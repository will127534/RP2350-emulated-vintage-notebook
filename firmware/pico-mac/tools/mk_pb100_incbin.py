#!/usr/bin/env python3
"""Make incbin_pb100/umac-rom.h and umac-disc.h for the PowerBook 100 build (CMake option UMAC_PB100).

    mk_pb100_incbin.py --rom <ROM file> --disk <start-up disk image> [--size 800x600 | 640x400]

--size must be the picture size the firmware is built for (CMake UMAC_DISP_WIDTH / HEIGHT): 800x600 applies the table of
screen changes pb_screen_patch from umac src/pb100.c, 640x400 leaves the ROM's own screen.

The ROM (256 KB, checksum 96645F9C) gets umac's own disk driver in the place of its floppy driver and a corrected checksum,
exactly as pb100_rom_patch() in umac src/pb100.c does for the Pi test program; in flash it cannot be patched at run time."""
import argparse, re, struct, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
SONY_AT = 0x2CC94               # 'DRVR' ".Sony" in this ROM
PV_SONY_ADDR = 0xC00069         # umac include/machw.h


def header(data: bytes, path: Path) -> None:
    with path.open("w", newline="\n") as f:
        for i in range(0, len(data), 12):
            f.write("  " + ", ".join("0x%02x" % b for b in data[i:i + 12]) + ",\n")


def table_patch(rom: bytearray, c_text: str, name: str) -> int:
    """The changes of one table in pb100.c (pb_screen_patch: 800x600; pb_boot_patch: the start-up); every old byte is
    checked before anything is changed."""
    table = re.search(name + r"\[\] = \{\n(.*?)\n\};", c_text, re.S).group(1)
    rows = re.findall(r"\{ (0x[0-9a-f]+), (\d), \{ ([^}]*) \},\s*\{ ([^}]*) \}\s*\}", table)
    if len(rows) != len(table.splitlines()):
        raise ValueError(name + ": a line of the table was not understood")
    todo = []
    for at, n, old, new in rows:
        at, n = int(at, 16), int(n)
        old, new = (bytes(int(x, 16) for x in t.split(", ")) for t in (old, new))
        if len(old) != n or len(new) != n or rom[at:at + n] != old:
            raise ValueError(f"ROM differs at {at:#x}")
        todo.append((at, new))
    for at, new in todo:
        rom[at:at + len(new)] = new
    return len(todo)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--disk", type=Path, required=True)
    ap.add_argument("--size", choices=("800x600", "640x400"), default="800x600")
    a = ap.parse_args()
    rom = bytearray(a.rom.read_bytes())
    if len(rom) != 0x40000 or rom[:4] != bytes.fromhex("96645f9c"):
        sys.exit("not the PowerBook 100 ROM (256 KB, checksum 96645F9C)")
    if rom[SONY_AT + 0x12:SONY_AT + 0x18] != b"\x05.Sony":
        sys.exit("no .Sony driver where it should be")
    c_text = (HERE / "../external/umac/src/pb100.c").read_text()
    boot = table_patch(rom, c_text, "pb_boot_patch")
    changes = table_patch(rom, c_text, "pb_screen_patch") if a.size == "800x600" else 0
    drv = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", (HERE / "../external/umac/include/sonydrv.h").read_text()))
    rom[SONY_AT:SONY_AT + len(drv)] = drv
    struct.pack_into(">I", rom, SONY_AT + len(drv) - 4, PV_SONY_ADDR)
    struct.pack_into(">I", rom, 0, sum(struct.unpack(">%dH" % ((len(rom) - 4) // 2), rom[4:])) & 0xFFFFFFFF)
    out = HERE / "../incbin_pb100"
    out.mkdir(exist_ok=True)
    header(bytes(rom), out / "umac-rom.h")
    disk = a.disk.read_bytes()
    header(disk, out / "umac-disc.h")
    print(f"picture {a.size}: {changes} screen changes; start-up: {boot} changes")
    print(f"ROM {len(rom)} bytes, driver {len(drv)} bytes at {SONY_AT:#x}, checksum {rom[:4].hex()}; disk {len(disk)} bytes")


if __name__ == "__main__":
    main()
