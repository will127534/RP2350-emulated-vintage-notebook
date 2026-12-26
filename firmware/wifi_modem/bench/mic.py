#!/usr/bin/env python3
"""mic.py <seconds> [label] : record the room microphone on the Pi (Razer Seiren X) and print, per half second,
the level and the strongest tone between 150 and 4000 Hz with how far it stands above the rest"""
import subprocess,sys,struct,math,re,wave,cmath
secs=float(sys.argv[1]); label=sys.argv[2] if len(sys.argv)>2 else ""
card=None
for l in subprocess.run(["arecord","-l"],capture_output=True,text=True).stdout.splitlines():
    m=re.match(r"card (\d+):.*Seiren",l)
    if m: card=m.group(1)
if card is None: sys.exit("no Seiren microphone found")
f="/dev/shm/mic.wav"
r=subprocess.run(["arecord","-q","-D","plughw:%s,0"%card,"-f","S16_LE","-r","16000","-c","1","-d",str(int(secs)),f],capture_output=True,text=True)
if r.returncode: sys.exit("arecord: "+r.stderr.strip())
w=wave.open(f); n=w.getnframes(); d=struct.unpack("<%dh"%n,w.readframes(n)); R=16000; W=R//2
def goertzel(x,fr):
    k=2*math.cos(2*math.pi*fr/R); s1=s2=0.0
    for v in x: s0=v+k*s1-s2; s2=s1; s1=s0
    return math.sqrt(max(0.0,s1*s1+s2*s2-k*s1*s2))/len(x)*2
out=[]
for i in range(0,n-W+1,W):
    x=d[i:i+W]; rms=math.sqrt(sum(v*v for v in x)/W)
    tone=goertzel(x[:4000],445)
    out.append("%5.0f/%-5.0f"%(rms,tone))
print(label,"rms/445 Hz part per 0.5 s:"," ".join(out))
import os; os.remove(f)
