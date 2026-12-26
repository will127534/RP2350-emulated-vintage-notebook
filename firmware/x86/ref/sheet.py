"""sheet.py <out.png> <names in shots...> : several screenshots side by side, to look at them in one go"""
import sys
from PIL import Image
im=[Image.open("shots/%s.png"%n).convert("RGB") for n in sys.argv[2:]]; w,h=im[0].size; c=2
o=Image.new("RGB",(w*c+8,(h+8)*((len(im)+1)//2)),"red")
for i,p in enumerate(im): o.paste(p,((w+8)*(i%c),(h+8)*(i//c)))
o.save(sys.argv[1])
