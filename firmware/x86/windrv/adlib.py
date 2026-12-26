#!/usr/bin/env python3
"""adlib.py <image with Windows 3.1> <new image> [general]
A copy of the image with Windows' own driver for the Ad Lib card (MSADLIB.DRV, VADLIBD.386, taken from ../img/win31.iso or $WIN31_ISO) set up as Control
Panel > Drivers would do it, for the card of x86/pc/adlib.c at port 388h. The Sound Blaster driver (sound.py) stays as it is; the two do not need
each other. Files that the image has already are not touched. The MIDI Mapper is set to "Ad Lib", Windows' own choice: channels 13-16, where Windows' files (CANYON.MID)
have their short version. With `general': "Ad Lib general", all 16 channels: for other files, most of which use 1-10 only and are silent otherwise; CANYON.MID then plays
both its versions at once. Later by hand: Control Panel > MIDI Mapper > Name. Needs fat16.py (x86/ref) and winiso.py beside it."""
import sys, os, re, shutil
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../ref')
import fat16, winiso
base, new = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__)); F = winiso.files(os.environ.get("WIN31_ISO", os.path.join(here, "../img/win31.iso")))
def setkeys(t, sec, kv):
    """as in sound.py: key=value lines in a section, made if it is not there; device= lines may stand there many times"""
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
def have(p):
    try: return I.get(p) is not None
    except Exception: return False
for d, cd, name in (("WINDOWS/SYSTEM", "MSADLIB.DR_", "MSADLIB.DRV"), ("WINDOWS/SYSTEM", "VADLIBD.38_", "VADLIBD.386"), ("WINDOWS/SYSTEM", "MIDIMAP.DR_", "MIDIMAP.DRV"),
        ("WINDOWS/SYSTEM", "MIDIMAP.CF_", "MIDIMAP.CFG"), ("WINDOWS/SYSTEM", "MCISEQ.DR_", "MCISEQ.DRV"), ("WINDOWS/SYSTEM", "TIMER.DR_", "TIMER.DRV"), ("WINDOWS", "CANYON.MI_", "CANYON.MID")):
    if not have(d+"/"+name): I.put(d, name, winiso.unpack(F[cd])); print("  put", d+"/"+name)
def edit(path, name, f):
    t = I.get((path+"/" if path else "")+name).decode("latin1"); I.put(path, name, f(t).encode("latin1"))
def system(t):
    sec = re.split(r"(?im)^\[drivers\]", t); used = re.findall(r"(?im)^(midi\d*)=(\S*)", re.split(r"(?m)^\[", sec[1])[0]) if len(sec) > 1 else []
    k = next((k for k, v in used if v.lower() == "msadlib.drv"), None) or next(n for n in ["midi"]+["midi%d" % i for i in range(1, 10)] if n not in [u[0].lower() for u in used])
    t = setkeys(t, "drivers", [("timer", "timer.drv"), ("midimapper", "midimap.drv"), (k, "msadlib.drv")])
    return setkeys(setkeys(t, "386Enh", [("device", "vadlibd.386")]), "mci", [("Sequencer", "mciseq.drv")])
edit("WINDOWS", "SYSTEM.INI", system)
edit("WINDOWS", "CONTROL.INI", lambda t: setkeys(t, "drivers.desc", [("msadlib.drv", "Ad Lib")]))
want = b"Ad Lib general" if "general" in sys.argv[3:] else b"Ad Lib"
# the Mapper's file MIDIMAP.CFG (Windows 3.1 source: SONIC/CPL/MIDI/MIDIMAP.C, midimapheader_tag): the word at offset 6 is the number of the setup in use, the word at 14 the number of entries; entries of 54 bytes from 18 on: name, description, number, place
c = bytearray(I.get("WINDOWS/SYSTEM/MIDIMAP.CFG")); w = lambda p: c[p] | c[p+1] << 8
n = next(w(p+48) for p in range(18, 18+54*w(14), 54) if c[p:p+16].split(b"\0")[0] == want)
if w(6) != n: c[6:8] = bytes((n & 255, n >> 8)); I.put("WINDOWS/SYSTEM", "MIDIMAP.CFG", bytes(c))
I.flush(); I.f.close()
print(new, "with the Ad Lib driver, MIDI Mapper on", want.decode())
