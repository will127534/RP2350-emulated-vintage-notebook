#!/usr/bin/env python3
"""boottime.py : on a pbbench just started (port 7072): watch for the Finder becoming the running program and print the
Mac's own clock (Ticks, 60 a second since its start) at that moment"""
import socket
s=socket.create_connection(("127.0.0.1",7072)); f=s.makefile("r")
def cmd(c): s.sendall((c+"\n").encode()); return f.readline().strip()
def peek(a,n): return bytes(int(x,16) for x in cmd("peek %x %d"%(a,n)).split()[-n:])
for i in range(4000):
    cmd("wait 100")
    if b"Finder" in peek(0x910,8):
        t=int.from_bytes(peek(0x16a,4),"big"); print("Finder running at Mac clock %.1f s (%d ticks)"%(t/60,t)); break
else: print("no Finder")
