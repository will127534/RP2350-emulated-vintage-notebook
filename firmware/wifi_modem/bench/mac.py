#!/usr/bin/env python3
"""Drive macbench: mac.py <port> "cmd" "cmd" ...   (shot <name> is turned into <name>.png)"""
import socket,sys,subprocess,struct,zlib
def png(p):
    d=open(p,"rb").read(); h,r=d.split(b"\n",2)[1],d.split(b"\n",2)[2]; w,hh=map(int,h.split()); rb=(w+7)//8
    raw=b"".join(b"\0"+bytes(x^255 for x in r[y*rb:(y+1)*rb]) for y in range(hh)); c=lambda t,b: struct.pack(">I",len(b))+t+b+struct.pack(">I",zlib.crc32(t+b))
    open(p.rsplit(".",1)[0]+".png","wb").write(b"\x89PNG\r\n\x1a\n"+c(b"IHDR",struct.pack(">IIBBBBB",w,hh,1,0,0,0,0))+c(b"IDAT",zlib.compress(raw,9))+c(b"IEND",b""))
s=socket.create_connection(("127.0.0.1",int(sys.argv[1]))); f=s.makefile("r")
for c in sys.argv[2:]:
    if c.startswith("shot "): c+=".pbm"
    s.sendall((c+"\n").encode()); r=f.readline().strip()
    if r!="ok": print(c,"->",r)
    if c.startswith("shot "): png(c[5:])
