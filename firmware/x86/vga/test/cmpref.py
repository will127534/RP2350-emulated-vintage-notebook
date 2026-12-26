"""cmpref.py <dir with frompic's pictures as PNG> : against x86/ref/shots/1bit_grey_svga_bw_big_*.png (onebit.py's)"""
import sys
from PIL import Image, ImageChops
for n in "program_manager dialog file_manager paintbrush".split():
    a = Image.open(sys.argv[1] + "/%s.png" % n).convert("L"); b = Image.open("../../ref/shots/1bit_grey_svga_bw_big_%s.png" % n).convert("L")
    print(n, sum(ImageChops.difference(a, b).histogram()[1:]), "dots differ")
