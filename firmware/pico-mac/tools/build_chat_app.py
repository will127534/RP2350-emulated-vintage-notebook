#!/usr/bin/env python3
"""Wrap the Chat program (mac_app/chat, built on the bring-up Pi by its build.sh) as a Mac application.

    build_chat_app.py --bin chat.bin --rsrc Chat.rsrc                 the application's resource fork
    build_chat_app.py --bin chat.bin --image Chat.img [--kb 800]      a small disk image holding it (for tests)
    build_chat_app.py --bin chat.bin --disk in.img --out out.img [--to FOLDER]   put it on an existing disk image
    ... --models a,b,c [--model a]      start with these names in the Model menu (and this one chosen): for tests

The settings (host, path, model, API key) are 'STR ' 128-131 in the application's own file: the program rewrites them
when Settings is saved, so the file must be on a disk that can be written. The key is empty here; the user types it.
The Model menu's names are 'MLst' 128 (a length word, then the names, each ended by a zero, in alphabetical order):
empty here, filled by the program from the host's list.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs: icon positions, folder info)
import machfs  # noqa: E402
import macresources  # noqa: E402

CREATOR = b"VCHT"
APP_NAME = "Chat"
BELOW_A5 = 256                          # QuickDraw's globals (206 bytes) live just below A5
BTN, STATIC, EDIT, DISABLED = 4, 8, 16, 128

SETTINGS = [                            # (top, left, bottom, right), type, text -- numbered from 1; chat.c uses 4, 6, 8, 10
    ((206, 330, 226, 400), BTN, "Save"),
    ((206, 240, 226, 310), BTN, "Cancel"),
    ((12, 12, 28, 80), STATIC | DISABLED, "Host:"),
    ((12, 86, 28, 400), EDIT, ""),
    ((40, 12, 56, 80), STATIC | DISABLED, "Path:"),
    ((40, 86, 56, 400), EDIT, ""),
    ((68, 12, 84, 80), STATIC | DISABLED, "Model:"),
    ((68, 86, 84, 400), EDIT, ""),
    ((96, 12, 112, 80), STATIC | DISABLED, "API key:"),
    ((96, 86, 160, 400), EDIT, ""),
    ((164, 12, 198, 400), STATIC | DISABLED, "Kept in this program's file. A key in Chat Key.txt on the SD card is used instead of this one."),
]
MESSAGE = [
    ((100, 300, 120, 370), BTN, "OK"),
    ((10, 16, 92, 370), STATIC | DISABLED, "^0"),
]


def pstr(s: str) -> bytes:
    b = s.encode("mac_roman")
    return bytes([len(b)]) + b


def ditl(items) -> bytes:
    out = struct.pack(">H", len(items) - 1)
    for rect, kind, text in items:
        t = text.encode("mac_roman")
        out += struct.pack(">I4hBB", 0, *rect, kind, len(t)) + t + (b"\0" if len(t) & 1 else b"")
    return out


def icon() -> bytes:
    """32 x 32: a speech bubble with three dots, and its mask."""
    img = [[0] * 32 for _ in range(32)]
    mask = [[0] * 32 for _ in range(32)]
    def inside(x, y):
        if 3 <= x <= 28 and 5 <= y <= 21:
            cx = 6 if x < 6 else 25 if x > 25 else x
            cy = 8 if y < 8 else 18 if y > 18 else y
            return (x - cx) ** 2 + (y - cy) ** 2 <= 10
        return 8 <= x <= 14 and 21 < y <= 27 and x - 8 <= 27 - y + 0 and y - 21 <= 14 - x + 6   # the tail
    for y in range(32):
        for x in range(32):
            if inside(x, y):
                mask[y][x] = 1
                edge = not all(inside(x + dx, y + dy) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))
                img[y][x] = 1 if edge else 0
    for cx in (10, 16, 22):
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                img[13 + dy][cx + dx] = 1
    pack = lambda rows: b"".join(struct.pack(">I", int("".join(map(str, r)), 2)) for r in rows)
    return pack(img) + pack(mask)


def build_app(code: bytes, models=(), model: str = "") -> machfs.File:
    jump = struct.pack(">HHHH", 0, 0x3F3C, 1, 0xA9F0)                   # entry 0: offset 0 of segment 1, LoadSeg
    code0 = struct.pack(">IIII", 32 + len(jump), BELOW_A5, len(jump), 32) + jump
    code1 = struct.pack(">HH", 0, 1) + code
    R = macresources.Resource
    res = [
        R(b"CODE", 0, data=code0),
        R(b"CODE", 1, data=code1),
        R(b"DLOG", 128, data=struct.pack(">4hHBBBBIH", 120, 190, 358, 602, 1, 1, 0, 0, 0, 0, 128) + pstr("")),
        R(b"DITL", 128, data=ditl(SETTINGS)),
        R(b"ALRT", 129, data=struct.pack(">4hHH", 150, 206, 280, 594, 129, 0x5555)),
        R(b"DITL", 129, data=ditl(MESSAGE)),
        R(b"STR ", 128, data=pstr("api.openai.com")),
        R(b"STR ", 129, data=pstr("/v1/responses")),
        R(b"STR ", 130, data=pstr(model)),
        R(b"STR ", 131, data=pstr("")),
        R(b"MLst", 128, data=(lambda b: struct.pack(">H", len(b)) + b)(b"".join(m.encode("ascii") + b"\0" for m in sorted(set(models))))),
        R(b"ICN#", 128, data=icon()),
        R(b"FREF", 128, data=b"APPL" + struct.pack(">H", 0) + pstr("")),
        R(b"BNDL", 128, data=CREATOR + struct.pack(">HH", 0, 1) + b"ICN#" + struct.pack(">HHH", 0, 0, 128) + b"FREF" + struct.pack(">HHH", 0, 0, 128)),
        R(CREATOR, 0, data=pstr("Chat 1.0")),
        R(b"SIZE", -1, data=struct.pack(">HII", 0x5880, 384 * 1024, 256 * 1024)),      # 32-bit clean, MultiFinder aware, background null events
    ]
    app = machfs.File()
    app.type, app.creator, app.flags = b"APPL", CREATOR, 0x2000
    app.rsrc = bytearray(macresources.make_file(res))
    return app


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", type=Path, required=True)
    ap.add_argument("--rsrc", type=Path)
    ap.add_argument("--image", type=Path)
    ap.add_argument("--kb", type=int, default=800)
    ap.add_argument("--disk", type=Path)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--to", default="")
    ap.add_argument("--volume", default="Pico Sys7")
    ap.add_argument("--models", default="", help="names for the Model menu, with commas between them (tests)")
    ap.add_argument("--model", default="", help="the model chosen at the start (tests)")
    a = ap.parse_args()
    app = build_app(a.bin.read_bytes(), [m for m in a.models.split(",") if m], a.model)
    if a.rsrc:
        a.rsrc.write_bytes(app.rsrc)
        print(f"{a.rsrc}: {len(app.rsrc)} bytes")
    if a.image:
        v = machfs.Volume()
        v.name = "Chat"
        app.x, app.y = 40, 30
        v[APP_NAME] = app
        a.image.write_bytes(v.write(size=a.kb * 1024, align=512, desktopdb=False, bootable=False))
        print(f"{a.image}: {a.kb} KB disk with {APP_NAME}")
    if a.disk:
        raw = a.disk.read_bytes()
        v = machfs.Volume()
        v.read(raw)
        v.name = a.volume
        node = v
        for part in [p for p in a.to.split("/") if p]:
            node = node[part]
        node[APP_NAME] = app
        a.out.write_bytes(v.write(size=len(raw), align=512, desktopdb=False, bootable=True))
        print(f"{a.out}: {APP_NAME} in '{a.to or a.volume}'")


if __name__ == "__main__":
    main()
