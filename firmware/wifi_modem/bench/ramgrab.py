#!/usr/bin/env python3
"""ramgrab.py <out> : copy the running test Mac (macbench) 8 MB of Mac memory to a file, found in /proc/<pid>/mem by the Finder name at 0x910"""
import os,sys,subprocess
pid=subprocess.check_output(["pidof","macbench"]).split()[0].decode()
for l in open("/proc/%s/maps"%pid):
    p=l.split(); a,b=[int(x,16) for x in p[0].split("-")]
    if "r" not in p[1] or b-a<0x800000: continue
    with open("/proc/%s/mem"%pid,"rb") as f:
        for base in range(a,b-0x800000+1,0x1000):
            f.seek(base+0x400)
            try: d=f.read(0x10)
            except OSError: break
            f.seek(base+0x2ae); r=f.read(4)
            if r==b"\x00\x80\x00\x00":
                f.seek(base); open(sys.argv[1],"wb").write(f.read(0x800000)); print("pid",pid,"ram at",hex(base)); sys.exit(0)
print("not found")
