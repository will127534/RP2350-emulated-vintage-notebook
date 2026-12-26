#!/usr/bin/env python3
"""Add MacTCP, MacPPP, MacWeb, Telnet and MacTCP Ping to the System 7 flash image: build_network_disk.py <in.img> <out.img>
The result still has to be booted once, writable, in bench/macbench so that Finder builds its desktop file and MacTCP / PPP get configured."""
import struct, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "pico-mac" / "tools"))
import build_system7_image as b          # also patches machfs (icon positions)
import machfs
NET = ROOT / "downloads" / "network"
def vol(p): v = machfs.Volume(); v.read(Path(p).read_bytes()); return v
def ad(p): return b.make_file_from_appledouble(next(NET.glob(p)))
v = vol(sys.argv[1]); v.name = 'Pico Sys7'; tcp = vol(NET / "tcpip.hfs"); web = vol(NET / "macweb.hfs")
sf = v["System Folder"]
sf["Control Panels"]["MacTCP"] = b.clone_item(tcp["MacTCP Software"]["MacTCP"])
sf["Control Panels"]["Config PPP"] = ad("**/Config PPP.rsrc")
sf["Extensions"]["PPP"] = ad("**/PPP.rsrc")
f = machfs.Folder(); v["Internet"] = f
f["MacWeb"] = b.clone_item(web["MacWeb 2.0c+"])
t = ad("**/NCSA Telnet 2.7b4 (fat).rsrc"); t.data = bytearray(); f["NCSA Telnet"] = t      # the data fork is PowerPC code
f["MacTCP Ping"] = b.clone_item(tcp["TCP/IP Utilities"]["MacTCP Ping"])
for i, n in enumerate(f): f[n].x, f[n].y = 40 + 110 * i, 40
for n in ("Trash", "Desktop Folder"):
    if n in v and not len(v[n]): pass
size = len(Path(sys.argv[1]).read_bytes())
out = v.write(size=size, align=512, desktopdb=False, bootable=True)
Path(sys.argv[2]).write_bytes(out)
print(sys.argv[2], len(out))
for n, x in (("MacTCP", sf["Control Panels"]["MacTCP"]), ("Config PPP", sf["Control Panels"]["Config PPP"]), ("PPP", sf["Extensions"]["PPP"]), *f.items()):
    import macresources
    ver = [r for r in macresources.parse_file(bytes(x.rsrc)) if r.type == b"vers" and r.id == 1]
    print(f"  {n}: {x.type} {x.creator} {len(x.rsrc)} bytes", ver and ver[0].data[7:7 + ver[0].data[6]].decode("mac_roman"))
