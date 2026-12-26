"""cmpdir.py <dir a> <prefix a> <dir b> <prefix b> : counts the pixels that differ between pictures of the same name"""
import sys, glob, os
a, pa, b, pb = sys.argv[1:]; n = same = 0
for f in sorted(glob.glob(a + "/" + pa + "*.ppm")):
    g = b + "/" + pb + os.path.basename(f)[len(pa):]
    if not os.path.exists(g): continue
    x, y = open(f, "rb").read(), open(g, "rb").read(); n += 1
    d = sum(x[i:i+3] != y[i:i+3] for i in range(15, len(x), 3)) if x != y else 0
    same += not d
    if d: print(os.path.basename(f), d, "pixels")
print(n, "pictures,", same, "the same")
