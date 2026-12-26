#!/usr/bin/env python3
"""sound.py <image with Windows 3.1> <new image> [noblaster]
A copy of the image with Windows' own driver for the Sound Blaster 1.5 (SNDBLST2.DRV, VSBD.386, taken from ../img/win31.iso or $WIN31_ISO) set up as Control
Panel > Drivers would do it, for the card of x86/pc/snd.c: port 220h, interrupt 5, DMA 1. Without `noblaster' also SET BLASTER in AUTOEXEC.BAT, for DOS programs.
Any installed Windows will do as the base. Needs fat16.py (x86/ref) and winiso.py beside it."""
import sys, os, re, shutil
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../ref')
import fat16, winiso
base, new = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__)); F = winiso.files(os.environ.get("WIN31_ISO", os.path.join(here, "../img/win31.iso")))
def setkeys(t, sec, kv, first=False):
    """key=value lines in a section, made if it is not there; device= lines may stand there many times"""
    if not re.search(r"(?im)^\["+re.escape(sec)+r"\]", t): t = t.rstrip("\r\n\x1a")+"\r\n\r\n["+sec+"]\r\n"
    a, h, b = re.split(r"(?im)^(\["+re.escape(sec)+r"\][^\r\n]*)", t, maxsplit=1); m = re.search(r"(?m)^\[", b); e = m.start() if m else len(b); b, c = b[:e], b[e:]
    for k, v in kv:
        n = 0
        if k == "device":
            if re.search(r"(?im)^device="+re.escape(v)+r"\s*$", b): continue
        else: b, n = re.subn(r"(?im)^"+re.escape(k)+r"=[^\r\n]*", lambda _: k+"="+v, b, count=1)
        if not n: b = "\r\n"+k+"="+v+b
    return a+h+b+c
shutil.copy(base, new); os.chmod(new, 0o644); I = fat16.Fat(new)
for cd, name in ("SNDBLST2.DR_", "SNDBLST2.DRV"), ("VSBD.38_", "VSBD.386"): I.put("WINDOWS/SYSTEM", name, winiso.unpack(F[cd]))
def edit(path, name, f):
    t = I.get((path+"/" if path else "")+name).decode("latin1"); u = f(t); I.put(path, name, u.encode("latin1")); return u
edit("WINDOWS", "SYSTEM.INI", lambda t: setkeys(setkeys(setkeys(t, "drivers", [("wave", "sndblst2.drv")]), "386Enh", [("device", "vsbd.386")]), "sndblst.drv", [("dmachannel", "1"), ("int", "5"), ("port", "220")]))
edit("WINDOWS", "CONTROL.INI", lambda t: setkeys(t, "drivers.desc", [("sndblst2.drv", "Creative Labs Sound Blaster 1.5")]))
if "noblaster" not in sys.argv[3:]:
    edit("", "AUTOEXEC.BAT", lambda t: t if "BLASTER=" in t.upper() else t.replace("\x1a", "").rstrip("\r\n")+"\r\nSET BLASTER=A220 I5 D1 T3\r\n")
I.flush(); I.f.close()
print(new, "with the Sound Blaster driver")
