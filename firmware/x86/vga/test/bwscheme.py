"""bwscheme.py <image> <copy> : a copy of a Windows 3.1 image whose WIN.INI has a black and white colour scheme. Uses ../../ref/fat16.py"""
import sys, shutil; sys.path.insert(0, "../../ref")
import fat16
shutil.copy(sys.argv[1], sys.argv[2]); F = fat16.Fat(sys.argv[2])
w, k = "255 255 255", "0 0 0"
c = dict(Background=w, AppWorkspace=w, Window=w, WindowText=k, Menu=w, MenuText=k, ActiveTitle=k, InactiveTitle=w, TitleText=w, InactiveTitleText=k,
         ActiveBorder=w, InactiveBorder=w, WindowFrame=k, Scrollbar=w, ButtonFace=w, ButtonShadow="128 128 128", ButtonText=k, GrayText="128 128 128",
         Hilight=k, HilightText=w, ButtonHilight=w)
t = F.get("WINDOWS/WIN.INI").decode("latin1").replace("\r", "")
a, b = t.split("[colors]", 1) if "[colors]" in t else (t + "\n", "")
i = b.find("\n["); rest = b[i:] if i >= 0 else "\n"
F.put("WINDOWS", "WIN.INI", (a + "[colors]\n" + "".join("%s=%s\n" % x for x in c.items()) + rest).replace("\n", "\r\n").encode("latin1"))
F.flush(); F.f.close()
