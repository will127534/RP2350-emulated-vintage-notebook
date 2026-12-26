#!/usr/bin/env python3
"""enh.py <image> <switches> [ini:Section:line ...] [cfg:<line to add to CONFIG.SYS>] [-cfg:<word: drop lines with it>] [mem:4M]
Starts Windows on a scratch copy of the image and says whether it is still there after 6 s (graphics mode by the BIOS mode byte),
with the last lines of BOOTLOG.TXT."""
import sys,subprocess,shutil,fat16,re
img,sw,mods=sys.argv[1],sys.argv[2],sys.argv[3:]
R=lambda *a: subprocess.run(a,capture_output=True,text=True,encoding="latin1").stdout
R("./stop.sh"); shutil.copy(img,"enh.img"); F=fat16.Fat("enh.img")
cfg=F.get("CONFIG.SYS").decode().replace("\r",""); ini=F.get("WINDOWS/SYSTEM.INI").decode("latin1").replace("\r",""); mem="8M"
for m in mods:
    if m.startswith("ini:"):
        _,s,l=m.split(":",2); k=l.split("=")[0]
        a,b=ini.split("["+s+"]",1); b,sep,c=b.partition("\n["); 
        if "=" in l and k.lower()!="device": b=re.sub(r"(?im)^"+re.escape(k)+r"=.*\n?","",b)
        ini=a+"["+s+"]\n"+l+b+sep+c
    elif m.startswith("-ini:"): ini="\n".join(x for x in ini.split("\n") if m[5:].lower() not in x.lower())
    elif m.startswith("cfg:"): cfg=m[4:]+"\n"+cfg
    elif m.startswith("-cfg:"): cfg="\n".join(x for x in cfg.split("\n") if m[5:] not in x)
    elif m.startswith("mem:"): mem=m[4:]
F.put("","CONFIG.SYS",cfg.replace("\n","\r\n").encode()); F.put("WINDOWS","SYSTEM.INI",ini.replace("\n","\r\n").encode("latin1"))
if F.find(F.dir("WINDOWS"),"BOOTLOG.TXT"): F.rm(F.dir("WINDOWS"),"BOOTLOG.TXT")
F.flush(); F.f.close()
open("enh.ini","w").write(open("hd_dos.ini").read().replace("hd_dos","enh").replace("8M",mem))
R("./run.sh","enh.ini")
o=R("./rx.py","until C:","wait 1000","=CD \\WINDOWS","wait 300","=WIN "+sw+" /B","settle 3000 25000","peek 449 1","text","shot enh.ppm")
mode=re.search(r"peek 449 1 -> ok (..)",o); R("./stop.sh")
try: log=fat16.Fat("enh.img").get("WINDOWS/BOOTLOG.TXT").decode("latin1").split()
except AssertionError: log=["no BOOTLOG"]
print("%s %s -> %s | %s"%(sw,mods,"RUNNING, mode "+mode[1] if mode and mode[1]!="03" else "back at DOS" if mode else o[-300:],re.search(r"settle.*",o)[0][24:110] if "settle" in o else "")); print("     ",*log[-3:])
