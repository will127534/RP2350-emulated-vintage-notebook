"""onebit.py [-g | -d] <name> ... : shots/<name>.png as a 1-bit panel would show it, as shots/1bit_<name>.png
  (none)  black or white by brightness alone: light grey C0C0C0 turns white, dark grey 808080 black
  -g      the same, but dark grey as a checkerboard, so that greyed-out words and scroll bars stay different from black (1bit_grey_...)
  -d      ordered 4 x 4 dither of everything (1bit_dither_...)"""
import sys
from PIL import Image
a=sys.argv[1:]; m=a.pop(0) if a[0][0]=="-" else ""; B=[0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5]
for n in a:
    c=Image.open("shots/%s.png"%n).convert("RGB"); p=c.convert("L"); w,h=p.size; q=p.load(); k=c.load(); o=Image.new("1",(w,h)); r=o.load()
    for y in range(h):
        for x in range(w):
            v=q[x,y]
            if m=="-d": b=v>=B[(y&3)*4+(x&3)]*16+8
            elif m=="-g" and max(k[x,y])-min(k[x,y])<24 and 96<v<160: b=(x+y)&1
            else: b=v>=160
            r[x,y]=255 if b else 0
    o.save("shots/1bit_%s%s.png"%({"":"","-g":"grey_","-d":"dither_"}[m],n))
