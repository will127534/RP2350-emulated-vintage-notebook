#!/usr/bin/env python3
"""micraw.py <seconds> <out.wav> : record the Seiren microphone, 16 kHz mono, keep the file"""
import subprocess,sys,re
card=None
for l in subprocess.run(["arecord","-l"],capture_output=True,text=True).stdout.splitlines():
    m=re.match(r"card (\d+):.*Seiren",l)
    if m: card=m.group(1)
subprocess.run(["arecord","-q","-D","plughw:%s,0"%card,"-f","S16_LE","-r","16000","-c","1","-d",sys.argv[1],sys.argv[2]])
