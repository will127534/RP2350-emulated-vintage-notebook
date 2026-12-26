#!/usr/bin/env python3
"""An empty Mac (HFS) volume as a C table, for the firmware to write as a disk image file onto an SD card.

    make_blank_hfs.py [--mb 32] [--name "SD Disk"] --out ../incbin/blank-hfs.h

An empty volume is all zeros but for a few 512-byte blocks (directory block, bitmap, the two B-tree headers, the
spare directory block at the end), so the table is about 3 KB whatever the size."""
from __future__ import annotations
import argparse, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs)
import machfs  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--mb", type=int, default=32)
ap.add_argument("--name", default="SD Disk")
ap.add_argument("--out", type=Path, required=True)
a = ap.parse_args()
v = machfs.Volume()
v.name = a.name
img = v.write(size=a.mb * 1024 * 1024, align=512, desktopdb=False, bootable=False)
blocks = [i for i in range(0, len(img), 512) if any(img[i:i + 512])]
with open(a.out, "w", newline="\n") as f:
    f.write(f"/* made by tools/make_blank_hfs.py: an empty {a.mb} MB Mac volume named \"{a.name}\"; every block not listed is zeros */\n")
    f.write(f"#define BLANK_HFS_BYTES {len(img)}u\n#define BLANK_HFS_NAME \"{a.name}\"\n")
    f.write("static const struct { uint32_t block; uint8_t data[512]; } blank_hfs_blocks[] = {\n")
    for b in blocks:
        d = img[b:b + 512]
        f.write(f"  {{ {b // 512}, {{\n")
        for i in range(0, 512, 32):
            f.write("    " + ",".join(str(x) for x in d[i:i + 32]) + ",\n")
        f.write("  } },\n")
    f.write("};\n")
print(f"{a.out}: {len(blocks)} blocks of {len(img) // 512}")
