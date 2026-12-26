"""sheet.py <out> <columns> <scale> <picture> ... : pictures side by side"""
import sys
from PIL import Image
o,c,k=sys.argv[1],int(sys.argv[2]),float(sys.argv[3]); p=[Image.open(x).convert("RGB") for x in sys.argv[4:]]
w,h=p[0].size; w=int(w*k); h=int(h*k); r=-(-len(p)//c); S=Image.new("RGB",(c*w+(c-1)*8,r*h+(r-1)*8),(120,120,200))
for i,x in enumerate(p): S.paste(x.resize((w,h),Image.LANCZOS) if k!=1 else x,((i%c)*(w+8),(i//c)*(h+8)))
S.save(o)
