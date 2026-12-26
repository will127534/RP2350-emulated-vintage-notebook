#!/usr/bin/env python3
"""dots.py <a.ppm> <b.ppm> ... : how many dots of each b differ from a, by line"""
import sys
R=lambda f: open(f,"rb").read()[15:]; a=R(sys.argv[1])
for f in sys.argv[2:]:
    b=R(f); r={}
    for y in range(600):
        n=sum(a[i:i+3]!=b[i:i+3] for i in range(y*2400,y*2400+2400,3)) if a[y*2400:y*2400+2400]!=b[y*2400:y*2400+2400] else 0
        if n: r[y]=n
    print(f,sum(r.values()),"dots; line: dots",r if len(r)<8 else "%d lines"%len(r))
