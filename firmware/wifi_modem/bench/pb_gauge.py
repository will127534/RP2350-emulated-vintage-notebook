#!/usr/bin/env python3
"""pb_gauge.py <charger 0|1> <byte> ... : set the power manager value on the running pbbench (port 7072, Battery desk accessory
open at its first place) and read how many of the gauge 8 bars are filled, 6 s and 14 s after each change"""
import socket,sys,time
s=socket.create_connection(("127.0.0.1",7072)); f=s.makefile("r")
def cmd(c): s.sendall((c+"\n").encode()); return f.readline().strip()
def bars():
    cmd("shot /dev/shm/g.pbm"); d=open("/dev/shm/g.pbm","rb").read(); px=d[d.index(b"\n",d.index(b"\n")+1)+1:]
    n=0
    for k in range(8):
        x=102+7*k
        if sum(1 for y in range(40,56) if px[y*80+x//8]>>(7-x%8)&1)>=9: n+=1
    return n
ch=sys.argv[1]
for v in sys.argv[2:]:
    cmd("bat %s %s"%(v,ch)); cmd("wait 8000"); r=[bars()]
    for i in range(8):                      # the gauge averages: wait until three readings 8 s apart agree
        cmd("wait 8000"); r.append(bars())
        if len(r)>=3 and r[-1]==r[-2]==r[-3]: break
    print("byte %s (%.2f V) charger %s: %d bars  (readings %s)"%(v,5.12+int(v)/100,ch,r[-1],r),flush=True)
