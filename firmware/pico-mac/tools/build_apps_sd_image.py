#!/usr/bin/env python3
"""A Mac disk image for the SD card with every application the project already has: the 34 games, the programs and the System 6 utilities of assets/umac_flash_multifinder.img,
MacPaint 1.3 from umac_games_tools.img, the network programs of the flash disk, and the Chat program (mac_app/chat).

    build_apps_sd_image.py --out "Apps.img" [--mb 32]
"""
from __future__ import annotations
import argparse, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs)
import machfs  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--out", type=Path, required=True)
ap.add_argument("--mb", type=int, default=32)
ap.add_argument("--name", default="SD Apps")
ap.add_argument("--chat-bin", type=Path, default=HERE / "mac_app" / "chat" / "chat.bin",
                help="the built Chat program (mac_app/chat/build.sh); it goes on this disk because it keeps its settings in its own file")
a = ap.parse_args()

def vol(p):
    v = machfs.Volume(); v.read((ROOT / "assets" / p).read_bytes()); return v
full, old, net = vol("umac_flash_multifinder.img"), vol("umac_games_tools.img"), vol("umac_flash_system7_network.img")

v = machfs.Volume()
v.name = a.name
v["Games"] = full["Games"]
progs = full["Programs"]
progs["MacPaint 1.3"] = old["Programs"]["MacPaint 1.3"]
if "TeachText" in full["System 6 Extras"]:
    progs["TeachText"] = full["System 6 Extras"]["TeachText"]
v["Programs"] = progs
v["Utilities"] = full["System 6 Extras"]
v["Internet"] = net["Internet"]
v["Files"] = full["Files"]
if a.chat_bin.exists():
    import build_chat_app  # noqa: E402
    v["Chat"] = build_chat_app.build_app(a.chat_bin.read_bytes())
for i, k in enumerate(("Chat", "Games", "Programs", "Utilities", "Internet", "Files")):     # the window shows the first four or five
    if k in v:
        v[k].x, v[k].y = 40 + 80 * i, 30

def count(n):
    apps = files = size = 0
    for f in n.values():
        if isinstance(f, machfs.Folder):
            x, y, z = count(f); apps += x; files += y; size += z
        else:
            files += 1; size += len(f.data) + len(f.rsrc); apps += f.type == b"APPL"
    return apps, files, size
apps, files, size = count(v)
out = v.write(size=a.mb * 1024 * 1024, align=512, desktopdb=False, bootable=False)
a.out.write_bytes(out)
print(f"{a.out}: {len(out)} bytes, {apps} applications in {files} files, {size // 1024} K used")
