#!/usr/bin/env python3
"""A Mac disk image for the SD card with the Bad Apple player and its video file.

    build_bad_apple_sd_image.py --rsrc bad_apple.rsrc --media media.bin --out "Bad Apple.img" [--mb 40]

--rsrc from build_bad_apple_app.py, --media from build_bad_apple_media.py (512x384 at most for the 2026-12-21 player).
The player reads the video straight from the disk driver, so the file must sit in one piece: it does on a new volume."""
from __future__ import annotations
import argparse, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs)
import machfs  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--rsrc", type=Path, required=True)
ap.add_argument("--media", type=Path, required=True)
ap.add_argument("--out", type=Path, required=True)
ap.add_argument("--mb", type=int, default=40)
ap.add_argument("--name", default="Bad Apple")
a = ap.parse_args()

v = machfs.Volume()
v.name = a.name
app = machfs.File()
app.type, app.creator, app.flags = b"APPL", b"BAPL", 0x2100
app.rsrc = bytearray(a.rsrc.read_bytes())
app.x, app.y = 40, 30
data = machfs.File()
data.type, data.creator = b"BAPL", b"BAPL"
data.data = bytearray(a.media.read_bytes())
data.x, data.y = 150, 30
v["Bad Apple"] = app
v["Bad Apple Data"] = data
out = v.write(size=a.mb * 1024 * 1024, align=512, desktopdb=False, bootable=False)
a.out.write_bytes(out)
at = out.find(bytes(data.data[:4096]))
print(f"{a.out}: {len(out)} bytes; video file {len(data.data)} bytes, in one piece at {at}: {out[at:at + len(data.data)] == bytes(data.data)}")
