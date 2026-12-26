"""lib.py : the whole PC with (on) or without (off) the APM BIOS, driven by ../../msdos/drive.py. Images: $IMG/{plain,win,power}.img (mkimg.sh)"""
import os, re, shutil, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE + '/../../msdos')
import drive
IMG = os.environ.get('IMG', HERE + '/img')
def pc(which, image, out, *opts, mips=4, **k):
    """a PC on a copy of the image, at the prompt; mips 4 = about the notebook"""
    drive.HERE = HERE + '/' + which
    os.makedirs(out, exist_ok=True); shutil.copy(IMG + '/' + image + '.img', out + '/hd.img'); os.chmod(out + '/hd.img', 0o644)
    if not k.get('modem'): opts = ('-mips', mips) + opts
    return drive.PC(out + '/hd.img', out, opts=opts, **k)
def stat(p):
    s = p.do('stat'); return dict(t=float(re.search(r'time ([\d.]+)', s)[1]), n=int(re.search(r'instructions (\d+)', s)[1]), s=s)
def rate(p, sec):
    """million instructions a second of the machine's time over sec seconds"""
    a = stat(p); p.go(sec); b = stat(p); return (b['n'] - a['n']) / 1e6 / (b['t'] - a['t'])
def desktop(p, how, lim=60):
    """types win <how>; seconds and instructions until the last change of the picture before 2 quiet seconds"""
    import hashlib
    p.go("'win " + how); a = stat(p); p.go('enter'); h = None; last = a; f = p.out + '/q.ppm'
    while True:
        p.do('shot ' + f); s = stat(p); g = hashlib.md5(open(f, 'rb').read()).digest()
        if g != h: h = g; last = s
        if (s['t'] - last['t'] > 4 and s['t'] - a['t'] > 8) or s['t'] - a['t'] > lim: return last['t'] - a['t'], (last['n'] - a['n']) / 1e6
