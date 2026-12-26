#!/usr/bin/env python3
"""rx.py [-p port] <command> ... : drive refbench2 (default port 7091). Beside its own commands (see refbench2.c):
  =<text>        ftype <text>, then Enter
  until <text>   wait (at most 60 s) until the text screen shows <text>
  alt <key> / ctrl <key>   that key (one letter, or a scan code in hex) with Alt or Ctrl held
  go <x> <y>     move the pointer to that dot: into the top left corner, then along x, then y (Windows doubles a step of 4).
                 One PS/2 packet holds at most 127 counts and the emulator keeps the rest for the next event: small steps only
  click / dbl    left button, once or twice
  run <command>  Program Manager's File > Run
Lines of a text screen are printed one below the other, blank ones left out."""
import socket,sys,time
a=sys.argv[1:]; port=7091
if a[:1]==["-p"]: port=int(a[1]); a=a[2:]
s=socket.create_connection(("127.0.0.1",port)); f=s.makefile("r",encoding="latin1")
def do(c):
    s.sendall((c+"\n").encode()); return f.readline().strip("\n")
def show(r): print("\n".join(l for l in r.split("\x01") if l.strip()),flush=True)
LET=dict(zip("1234567890-=",range(2,14)))
for i,r in((0x10,"qwertyuiop[]"),(0x1e,"asdfghjkl;'"),(0x2c,"zxcvbnm,./")): LET.update(zip(r,range(i,i+99)))
LET[" "]=0x39
def held(m,k): do("down "+m); do("key %x"%(LET[k] if k in LET else int(k,16))); do("up "+m)
for c in a:
    if c.startswith("alt "): held("38",c[4:]); do("wait 300"); continue
    if c.startswith("ctrl "): held("1d",c[5:]); do("wait 300"); continue
    if c.startswith("go "):
        x,y=map(int,c.split()[1:])
        for i in range(14): do("mouse -100 -100 0"); do("wait 10")
        for q,n in(("mouse %d 0 0",x),("mouse 0 %d 0",y)):
            while n: k=4 if n>=8 else 1; do(q%k); do("wait 10"); n-=8 if k==4 else 1
        do("mouse 0 0 0"); do("wait 200"); continue
    if c in("click","dbl"):
        for i in range(1 if c=="click" else 2): do("mouse 0 0 1"); do("wait 60"); do("mouse 0 0 0"); do("wait 60")
        do("wait 400"); continue
    if c.startswith("run "): held("38","f"); do("wait 300"); do("type r"); do("wait 700"); do("type "+c[4:]+"\\n"); do("wait 1500"); continue
    if c[:1]=="=": do("ftype "+c[1:]+"\\n"); continue
    if c.startswith("until "):
        t=time.time()
        while c[6:] not in do("text"):
            if time.time()-t>60: print("NOT SEEN:",c[6:]); show(do("text")); sys.exit(1)
            do("wait 200")
        continue
    r=do(c)
    if c in("text","modes") or c.startswith("runzero"): show(r)
    elif r!="ok": print(c,"->",r,flush=True)
