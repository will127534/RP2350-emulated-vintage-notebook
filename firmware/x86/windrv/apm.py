#!/usr/bin/env python3
"""apm.py <image with Windows 3.1> <new image> [power | nopower]
A copy of the image with Windows' power management for the APM BIOS of x86/pc (apm_bios.h), as Setup's "MS-DOS System with APM" installs it: POWER.DRV, VPOWERD.386,
POWER.HLP from the Windows 3.1 ISO (../img/win31.iso or $WIN31_ISO) and their lines in SYSTEM.INI. `power': also DEVICE=C:\\DOS\\POWER.EXE in CONFIG.SYS (MS-DOS 6.22's own,
which must be in C:\\DOS), so that the DOS prompt rests too; `nopower' takes that line out. Without either CONFIG.SYS stays as it is.
Harmless on a firmware without APM: neither driver loads. A second run changes nothing. Needs fat16.py (x86/ref) and winiso.py beside it."""
import sys, os, re, shutil
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../ref')
import fat16, winiso
def setkey(t, sec, key, val, add=False):
    """key=val in a section that is there. add: one more line of that key, unless this one is there"""
    m = re.search(r"(?im)^\[" + re.escape(sec) + r"\][^\r\n]*", t)
    if not m: return t.rstrip("\r\n\x1a") + "\r\n\r\n[%s]\r\n%s=%s\r\n" % (sec, key, val)
    e = re.search(r"(?m)^\[", t[m.end():]); e = m.end() + e.start() if e else len(t); b = t[m.end():e]
    if add:
        if re.search(r"(?im)^" + re.escape(key) + r"=" + re.escape(val) + r"\s*$", b): return t
        n = 0
    else: b, n = re.subn(r"(?im)^" + re.escape(key) + r"=[^\r\n]*", lambda _: key + "=" + val, b, count=1)
    return t[:m.end()] + ("" if n else "\r\n%s=%s" % (key, val)) + b + t[e:]
def system_ini(t):
    m = re.search(r"(?im)^drivers=([^\r\n]*)", t[t.lower().index("[boot]"):]); d = m.group(1).split() if m else []
    if "power.drv" not in [x.lower() for x in d]: d.append("power.drv")
    t = setkey(t, "boot", "drivers", " ".join(d))
    t = setkey(t, "386Enh", "device", "vpowerd.386", True)
    return setkey(t, "boot.description", "system.drv", "MS-DOS System with APM")
def config_sys(t, on):
    ls = [l for l in t.replace("\x1a", "").splitlines() if not re.match(r"(?i)\s*device(high)?\s*=\s*\S*\\power\.exe", l)]
    if on:
        i = max([k for k, l in enumerate(ls) if re.match(r"(?i)\s*(device(high)?\s*=.*himem|dos\s*=)", l)], default=-1)
        ls.insert(i + 1, "DEVICE=C:\\DOS\\POWER.EXE")
    return "\r\n".join(ls).rstrip() + "\r\n"
def main(base, new, how=None):
    here = os.path.dirname(os.path.abspath(__file__)); F = winiso.files(os.environ.get("WIN31_ISO", os.path.join(here, "../img/win31.iso")))
    shutil.copy(base, new); os.chmod(new, 0o644); I = fat16.Fat(new)
    for cd, name in ("POWER.DR_", "POWER.DRV"), ("VPOWERD.38_", "VPOWERD.386"), ("POWER.HL_", "POWER.HLP"): I.put("WINDOWS/SYSTEM", name, winiso.unpack(F[cd]))
    I.put("WINDOWS", "SYSTEM.INI", system_ini(I.get("WINDOWS/SYSTEM.INI").decode("latin1")).encode("latin1"))
    if how:
        if how == "power" and I.find(I.dir("DOS"), "POWER.EXE") is None: sys.exit("no C:\\DOS\\POWER.EXE on this image")
        I.put("", "CONFIG.SYS", config_sys(I.get("CONFIG.SYS").decode("latin1"), how == "power").encode("latin1"))
    I.flush(); I.f.close()
    print(new, "with Windows' power management", "" if not how else "and POWER.EXE" if how == "power" else "without POWER.EXE")
if __name__ == "__main__": main(*sys.argv[1:4])
