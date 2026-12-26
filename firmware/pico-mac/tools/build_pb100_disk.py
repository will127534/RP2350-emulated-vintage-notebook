#!/usr/bin/env python3
"""Start-up disk for the PowerBook 100 build: the fresh System 7.1 install plus the notebook's own software.

    build_pb100_disk.py [--base ../../assets/pb100_system71.img] [--from ../../assets/umac_flash_system7_network.img]
                        [--out ../../assets/pb100_boot.img]

--base is what Apple's Installer made inside the emulated PowerBook ("System for Macintosh PowerBook
100"). From the Mac Plus disk come the things that were set up there: MacTCP and MacPPP with their settings, SuperClock,
the Internet, Games and Programs folders and the Notebook program. Nothing of the old System 7.0.1 itself is taken.
Start the result once, writable, in the Pi test program (pbbench) so that the Finder builds its desktop file; then
mk_pb100_incbin.py --disk <that image> for the firmware."""
from __future__ import annotations
import argparse, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image as b          # also patches machfs (icon positions)
import machfs


def vol(p: Path) -> machfs.Volume:
    v = machfs.Volume()
    v.read(p.read_bytes())
    return v


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", type=Path, default=HERE / "../../assets/pb100_system71.img")
    ap.add_argument("--from", dest="src", type=Path, default=HERE / "../../assets/umac_flash_system7_network.img")
    ap.add_argument("--out", type=Path, default=HERE / "../../assets/pb100_boot.img")
    a = ap.parse_args()
    raw = a.base.read_bytes()
    v, old = vol(a.base), vol(a.src)
    sf, osf = v["System Folder"], old["System Folder"]
    for folder, items in (("Control Panels", ("MacTCP", "Config PPP", "SuperClock!")), ("Extensions", ("PPP",)),
                          ("Preferences", ("MacTCP Prep", "PPP Preferences", "Internet Preferences", "MacWeb (2) Preferences"))):
        if folder not in sf:
            sf[folder] = machfs.Folder()
        for n in items:
            sf[folder][n] = b.clone_item(osf[folder][n])
    sf["MacTCP DNR"] = b.clone_item(osf["MacTCP DNR"])
    for n in ("Internet", "Games", "Programs"):
        v[n] = b.clone_item(old[n])
    # the Notebook program as it is built now (keyboard light, Wi-Fi, mouse, sound out), not the old disk's copy
    import build_notebook_app
    v["Notebook"] = build_notebook_app.build_app((HERE / "mac_app" / "notebook_app.bin").read_bytes())
    if "TeachText" in v["Programs"] and "TeachText" in v:       # 7.1 brought its own
        del v["Programs"]["TeachText"]
    # Icon places: in rows, so that nothing lies on top of something else when a window is first opened (the places the old
    # disk's Finder had given them made a heap in the new one's windows)
    def grid(folder, names):
        for i, n in enumerate(names):
            folder[n].x, folder[n].y = 48 + 96 * (i % 4), 40 + 64 * (i // 4)
    grid(v, [n for n in ("System Folder", "Internet", "Programs", "Games", "Notebook", "TeachText", "Read Me") if n in v])
    for n in ("Internet", "Programs", "Games"):
        grid(v[n], sorted(v[n].keys()))
    v.name = "PowerBook HD"             # machfs reads the Installer's volume back as "Untitled"
    out = bytearray(v.write(size=len(raw), align=512, desktopdb=False, bootable=True))
    out[:1024] = raw[:1024]             # the boot blocks the Installer wrote
    a.out.write_bytes(bytes(out))
    v2 = vol(a.out)
    used = sum(len(f.data) + len(f.rsrc) for _, f in v2.iter_paths() if not isinstance(f, machfs.Folder))
    print(f"{a.out.name}: {len(out)} bytes, volume '{v2.name}', {used // 1024} KB of files")


if __name__ == "__main__":
    main()
