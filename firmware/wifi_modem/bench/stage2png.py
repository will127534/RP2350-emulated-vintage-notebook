"""stage2png.py <stage.hex> <out.png> : the notebook's panel staging frame (800 gate lines of 75 bytes) as a picture"""
import struct, sys
from PIL import Image
w=[int(x,16) for l in open(sys.argv[1]) for x in l.split()]; b=b''.join(struct.pack('<I',x) for x in w)[:60000]
im=Image.new('1',(800,600)); px=im.load()
for x in range(800):
    for y in range(600):
        px[x,y]=255 if (b[x*75+74-y//8]>>(y%8))&1 else 0
im.save(sys.argv[2]); im.crop((400,0,800,40)).resize((1600,160)).save(sys.argv[2].replace('.png','_bar.png'))
