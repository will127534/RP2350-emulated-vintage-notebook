#!/usr/bin/env python3
"""Put one Mac file (resource fork and/or data fork, type, creator) into a folder of an HFS disk image.

    add_mac_file.py --disk in.img --out out.img --to "System Folder/Control Panels" --name "SuperClock!" \
        --rsrc SuperClock.rsrc --type cdev --creator MClk --flags 0x2000

Made for the SuperClock! control panel on the boot disk. The root window and the Internet folder are laid
out again as build_notebook_app.py does, because machfs reads no icon positions back.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs: icon positions, folder info)
import machfs  # noqa: E402


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--disk", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--to", required=True, metavar="FOLDER/FOLDER", help="folder on the disk ('' for the top)")
    ap.add_argument("--name", required=True)
    ap.add_argument("--rsrc", type=Path)
    ap.add_argument("--data", type=Path)
    ap.add_argument("--type", required=True)
    ap.add_argument("--creator", required=True)
    ap.add_argument("--volume", default="Pico Sys7", help="the disk's name (machfs does not read it back)")
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0, help="Finder flags (0x2000 = has a bundle)")
    a = ap.parse_args()
    raw = a.disk.read_bytes()
    v = machfs.Volume()
    v.read(raw)
    name = a.volume
    node = v
    for part in [p for p in a.to.split("/") if p]:
        node = node[part]
    f = machfs.File()
    f.type, f.creator, f.flags = a.type.encode("mac_roman"), a.creator.encode("mac_roman"), a.flags
    if a.rsrc:
        f.rsrc = bytearray(a.rsrc.read_bytes())
    if a.data:
        f.data = bytearray(a.data.read_bytes())
    node[a.name] = f
    v.name = name
    for i, n in enumerate(["System Folder", "Notebook", "Internet", "Programs", "Games"]):
        if n in v:
            v[n].x, v[n].y = 16 + 76 * i, 20
    if "Internet" in v:
        for i, n in enumerate(v["Internet"]):
            v["Internet"][n].x, v["Internet"][n].y = 40 + 110 * i, 40
    out = v.write(size=len(raw), align=512, desktopdb=False, bootable=True)
    a.out.write_bytes(out)
    print(f"{a.out}: {a.to}/{a.name} added, {len(f.rsrc)} + {len(f.data)} bytes; {name}: {len(out)} bytes")


if __name__ == "__main__":
    main()
