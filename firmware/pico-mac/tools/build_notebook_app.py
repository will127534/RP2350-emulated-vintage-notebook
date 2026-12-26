#!/usr/bin/env python3
"""Wrap the Notebook settings app (mac_app/notebook_app.S) as a classic Mac APPL and put it on a disk image.

    build_notebook_app.py --bin notebook_app.bin --disk in.img --out out.img

--bin is the assembled code (m68k-linux-gnu-as -m68000, ld -Ttext=0 -e start, objcopy -O binary --only-section=.text, from
the m68k-linux-gnu binutils). The app goes into the root of the disk as "Notebook", next to the folders.
The dialog layout here must match the item numbers in notebook_app.S.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs: icon positions, folder info)
import machfs  # noqa: E402
import macresources  # noqa: E402

DONOR = ROOT / "assets" / "bad_apple_shell_donor.rsrc"
# The donor's one jump-table entry (CODE 0) starts the program at 0x1738, counted from the end of CODE 1's 4-byte header.
# Until 2026-12-21 the code went in at 0x1738 of the whole resource, so the Mac entered it 4 bytes late: "pea V_QDPORT(a5)"
# was skipped, InitGraf took the return address on the stack as its pointer and put QuickDraw's globals over the Process
# Manager's jump table. A program that ends by returning from main (Missile Command) then died with "illegal instruction".
CODE1_HEADER = 4
CODE1_ENTRY_OFFSET = 0x1738
CREATOR = b"VNBK"
APP_NAME = "Notebook"

BTN, RADIO, STATIC, EDIT, DISABLED = 4, 6, 8, 16, 128

# (top, left, bottom, right), type, text -- numbered from 1 in this order
ITEMS = [
    ((496, 304, 516, 384), BTN, "Done"),                          # 1
    ((12, 16, 28, 300), STATIC | DISABLED, "Keyboard light"),     # 2
    ((34, 16, 54, 100), BTN, "Dimmer"),                           # 3
    ((34, 108, 54, 192), BTN, "Brighter"),                        # 4
    ((36, 204, 52, 384), STATIC | DISABLED, ""),                  # 5 level
    ((70, 16, 86, 300), STATIC | DISABLED, "Wi-Fi"),              # 6
    ((90, 16, 122, 384), STATIC | DISABLED, ""),                  # 7 status, two lines
    ((128, 16, 148, 100), BTN, "Scan"),                           # 8
    ((130, 108, 146, 384), STATIC | DISABLED, ""),                # 9 scan message
] + [((154 + 16 * i, 24, 170 + 16 * i, 384), RADIO, "") for i in range(8)] + [   # 10..17 networks
    ((289, 16, 305, 88), STATIC | DISABLED, "Password:"),         # 18
    ((289, 94, 305, 258), EDIT, ""),                              # 19
    ((287, 268, 307, 320), BTN, "Join"),                          # 20
    ((287, 326, 307, 384), BTN, "Forget"),                        # 21
    ((322, 16, 338, 300), STATIC | DISABLED, "Bluetooth mouse"),  # 22
    ((342, 16, 358, 384), STATIC | DISABLED, ""),                 # 23 status
    ((364, 16, 384, 100), BTN, "Find"),                           # 24
    ((366, 108, 382, 384), STATIC | DISABLED, ""),                # 25 message
] + [((390 + 16 * i, 24, 406 + 16 * i, 384), RADIO, "") for i in range(4)] + [   # 26..29 mice in pairing mode
    ((460, 16, 480, 100), BTN, "Pair"),                           # 30
    ((460, 108, 480, 232), BTN, "Forget mouse"),                  # 31
]
DIALOG_RECT = (44, 200, 572, 600)       # 400 x 528 on the 800 x 600 screen
MOVABLE_DBOX = 5


def pstr(s: str) -> bytes:
    b = s.encode("mac_roman")
    return bytes([len(b)]) + b


def ditl() -> bytes:
    out = struct.pack(">h", len(ITEMS) - 1)
    for rect, kind, text in ITEMS:
        data = text.encode("mac_roman")
        item = struct.pack(">I4hBB", 0, *rect, kind, len(data)) + data
        if len(item) & 1:
            item += b"\0"
        out += item
    return out


def dlog() -> bytes:
    return struct.pack(">4hhBBBBIh", *DIALOG_RECT, MOVABLE_DBOX, 1, 0, 0, 0, 0, 128) + pstr(APP_NAME)


def icon() -> bytes:
    """32 x 32: a little notebook with Wi-Fi waves above it. ICN# = icon + mask."""
    rows = [0] * 32
    def hline(y, x0, x1):
        for x in range(x0, x1 + 1):
            rows[y] |= 1 << (31 - x)
    def px(x, y):
        rows[y] |= 1 << (31 - x)
    for (r, y0) in ((9, 2), (6, 5), (3, 8)):        # waves
        for x in range(16 - r, 16 + r):
            dx = x - 15.5
            y = y0 + int(round((dx * dx) / (r * r) * 3))
            px(x, y)
    px(15, 11); px(16, 11); px(15, 12); px(16, 12)
    hline(14, 6, 25); hline(25, 6, 25)                # screen
    for y in range(14, 26):
        px(6, y); px(25, y)
    hline(26, 3, 28); hline(29, 2, 29)                # base
    for y in range(26, 30):
        px(3 + (y - 26) * 0, y) if y < 29 else None
    for y in range(26, 30):
        px(max(2, 3 - (y - 26) // 2), y); px(min(29, 28 + (y - 26) // 2), y)
    for y in range(16, 24, 2):                        # lines on the screen
        hline(y, 9, 9 + (y * 7) % 11)
    mask = []
    for y in range(32):
        m = 0
        if 1 <= y <= 13:
            m = 0
        mask.append(m)
    for y in range(14, 30):                           # solid under the notebook, waves keep their own pixels
        mask[y] = ((1 << 28) - 1) << 2
    for y in range(0, 14):
        mask[y] = rows[y] | (rows[y] << 1) | (rows[y] >> 1)
    return b"".join(struct.pack(">I", r) for r in rows) + b"".join(struct.pack(">I", m) for m in mask)


def build_app(code: bytes) -> machfs.File:
    donor = list(macresources.parse_file(DONOR.read_bytes()))
    res = []
    for r in donor:
        if r.type == b"CODE" and r.id == 1:
            c1 = bytearray(r.data)
            at = CODE1_HEADER + CODE1_ENTRY_OFFSET
            end = at + len(code)
            if end > len(c1):
                c1.extend(b"\0" * (end - len(c1)))
            c1[at:end] = code
            res.append(macresources.Resource(b"CODE", 1, data=bytes(c1)))
        elif r.type == b"CODE" and r.id == 0:
            res.append(r)
        elif r.type == b"BNDL":
            d = bytearray(r.data)
            d[0:4] = CREATOR
            res.append(macresources.Resource(b"BNDL", r.id, data=bytes(d)))
        elif r.type == b"FREF":
            res.append(r)
    res.append(macresources.Resource(b"ICN#", 128, data=icon()))
    res.append(macresources.Resource(CREATOR, 0, data=pstr("Notebook settings 1.0")))
    res.append(macresources.Resource(b"DLOG", 128, data=dlog()))
    res.append(macresources.Resource(b"DITL", 128, data=ditl()))
    res.append(macresources.Resource(b"SIZE", -1, data=struct.pack(">HII", 0x0080, 160 * 1024, 128 * 1024)))
    app = machfs.File()
    app.type = b"APPL"
    app.creator = CREATOR
    app.flags = 0x2000      # has bundle; the Finder sets "inited" itself
    app.data = bytearray()
    app.rsrc = bytearray(macresources.make_file(res))
    return app


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", type=Path, required=True)
    ap.add_argument("--disk", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--remove", action="append", default=[], metavar="FOLDER/NAME", help="also take a file off the disk")
    ap.add_argument("--replace-rsrc", action="append", default=[], metavar="FOLDER/NAME=FILE",
                    help="also give a file already on the disk a new resource fork (the Bad Apple player from build_bad_apple_app.py)")
    a = ap.parse_args()
    raw = a.disk.read_bytes()
    v = machfs.Volume()
    v.read(raw)
    v.name = "Pico Sys7"
    app = build_app(a.bin.read_bytes())
    v[APP_NAME] = app
    for where in a.remove:
        node = v
        parts = where.split("/")
        for part in parts[:-1]:
            node = node[part]
        del node[parts[-1]]
        print(f"{where}: removed")
    for spec in a.replace_rsrc:
        where, _, src = spec.partition("=")
        node = v
        for part in where.split("/"):
            node = node[part]
        node.rsrc = bytearray(Path(src).read_bytes())
        print(f"{where}: resource fork from {src}, {len(node.rsrc)} bytes")
    # machfs reads no icon positions back (all 0, 0), so lay them out again: one row in the disk window
    for i, n in enumerate(["System Folder", APP_NAME, "Internet", "Programs", "Games"]):
        if n in v:
            v[n].x, v[n].y = 16 + 76 * i, 20
    if "Internet" in v:                 # as build_network_disk.py placed them
        for i, n in enumerate(v["Internet"]):
            v["Internet"][n].x, v["Internet"][n].y = 40 + 110 * i, 40
    out = v.write(size=len(raw), align=512, desktopdb=False, bootable=True)
    a.out.write_bytes(out)
    print(f"{a.out}: {len(out)} bytes, {APP_NAME} {len(app.rsrc)} byte resource fork")


if __name__ == "__main__":
    main()
