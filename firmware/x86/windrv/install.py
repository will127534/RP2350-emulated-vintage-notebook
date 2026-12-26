#!/usr/bin/env python3
"""install.py <image with Windows> <new image> [normal|large] [key=value ...]
A copy of the image with VNBMONO.DRV as the display driver (made from ../img/win31.iso by make_vnbmono.py). large = 120 dots an
inch and the 8514 fonts. key=value: other lines for SYSTEM.INI [boot], to try grabbers (386grabber=vga.3gr 286grabber=vgacolor.2gr).
Any installed Windows will do as the base: only the driver, grabbers and fonts are changed."""
import sys, os, re, shutil, subprocess
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../ref')
import fat16
base, new = sys.argv[1:3]; big = "large" in sys.argv[3:]; extra = [a for a in sys.argv[3:] if "=" in a]
here = os.path.dirname(os.path.abspath(__file__)); out = os.path.join(here, "out"); iso = os.environ.get("WIN31_ISO", os.path.join(here, "../img/win31.iso"))
if not os.path.exists(out+"/VNBMONOL.DRV") or os.path.getmtime(out+"/VNBMONOL.DRV") < os.path.getmtime(here+"/make_vnbmono.py"):
    for v in "96", "120": subprocess.run([sys.executable, here+"/make_vnbmono.py", iso, out, v], check=True, stdout=subprocess.DEVNULL)
shutil.copy(base, new); os.chmod(new, 0o644); F = fat16.Fat(new)
drv = "VNBMONOL.DRV" if big else "VNBMONO.DRV"
boot = {"display.drv": drv.lower(), "386grabber": "vgadib.3gr", "286grabber": "vgamono.2gr",
        "fonts.fon": "8514sys.fon" if big else "vgasys.fon", "fixedfon.fon": "8514fix.fon" if big else "vgafix.fon", "oemfonts.fon": "8514oem.fon" if big else "vgaoem.fon"}
boot.update(a.split("=", 1) for a in extra)
def put(name): F.put("WINDOWS/SYSTEM", name, open(os.path.join(out, name), "rb").read())
put(drv)
for k in "386grabber", "286grabber": put(boot[k].upper())
if big:
    for n in "8514SYS 8514FIX 8514OEM SSERIFF SERIFF COURF SYMBOLF SMALLF".split(): put(n+".FON")
def setkeys(t, sec, kv):
    a, sec, b = re.split(r"(?i)\[("+re.escape(sec)+r")\]", t, maxsplit=1); b, s, c = b.partition("\r\n[")
    for k, v in kv.items():
        b, n = re.subn(r"(?im)^"+re.escape(k)+r"=[^\r\n]*", lambda m: k+"="+v, b, count=1)
        if not n: b = "\r\n"+k+"="+v+b
    return a+"["+sec+"]"+b+s+c
t = F.get("WINDOWS/SYSTEM.INI").decode("latin1"); t = setkeys(t, "boot", boot)
t = setkeys(t, "boot.description", {"display.drv": "VNB monochrome 800x600"+(" (large fonts)" if big else ""), "aspect": "100,120,120" if big else "100,96,96"})
F.put("WINDOWS", "SYSTEM.INI", t.encode("latin1"))
if big:
    t = F.get("WINDOWS/WIN.INI").decode("latin1")
    for x in "SSERIF", "SERIF", "COUR", "SYMBOL", "SMALL": t = re.sub(r"(?i)="+x+r"E\.FON", "="+x+"F.FON", t)
    if "[desktop]" not in t.lower(): t += "\r\n[desktop]\r\n"
    F.put("WINDOWS", "WIN.INI", re.sub(r"(?i)\(VGA res\)", "(8514/a res)", setkeys(t, "desktop", {"IconSpacing": "100"})).encode("latin1"))   # wider: the titles are
F.flush(); F.f.close()
n = os.path.basename(new)
open(os.path.splitext(new)[0]+".ini", "w").write("[pc]\nbios = ../bios.bin\nvga_bios = ../vgabios.bin\nmem_size = 8M\nvga_mem_size = 256K\nhda = %s\nfill_cmos = 1\n[display]\nwidth = 800\nheight = 600\n[cpu]\ngen = 3\nfpu = 0\n" % n)
print(new, drv, boot)
