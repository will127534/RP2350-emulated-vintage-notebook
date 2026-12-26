#!/usr/bin/env python3
"""drive.py: pcdos on a disk image, driven from Python. PC(image, folder) starts it (on the image itself: give it a copy), go() presses keys, pic() makes a PNG."""
import os, re, socket, struct, subprocess, sys, time, zlib
HERE = os.path.dirname(os.path.abspath(__file__))
KEY = dict(tab='0f', enter='1c', down='150', up='148', right='14d', left='14b', sp='39', esc='01', bs='0e', pgdn='151', home='147', end='14f')
SC = dict(zip('qwertyuiop', range(0x10, 0x1a))); SC.update(zip('asdfghjkl', range(0x1e, 0x27))); SC.update(zip('zxcvbnm', range(0x2c, 0x33)))
SC.update({'f%d' % (i + 1): 0x3b + i for i in range(10)}); SC['enter'] = 0x1c; SC['esc'] = 1; SC['sp'] = 0x39
KEY.update({'f%d' % (i + 1): '%02x' % (0x3b + i) for i in range(10)})
def png(ppm, out):
    d = open(ppm, 'rb').read(); _, wh, _, px = d.split(b'\n', 3); w, h = map(int, wh.split())
    raw = b''.join(b'\0' + px[y * w * 3:(y + 1) * w * 3:3] for y in range(h))
    c = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + c(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 0, 0, 0, 0)) + c(b'IDAT', zlib.compress(raw)) + c(b'IEND', b''))
class PC:
    def __init__(s, hda=None, out='.', port=7210, modem=0, opts=(), fda=None):
        s.out = out; s.procs = []; os.makedirs(out, exist_ok=True); s.log = open(out + '/bench.log', 'a')
        a = [HERE + '/pcdos', '-p', str(port), '-m', '8', '-fpu', '-vga', HERE + '/../vgabios.bin', *map(str, opts)]
        if hda: a += ['-hda', hda]
        if fda: a += ['-fda', fda]
        if modem:
            s.modemlog = out + '/modem.log'
            s.procs.append(subprocess.Popen([sys.executable, HERE + '/../pc/comtest/pppmodem.py', str(modem), s.modemlog], stdout=s.log, stderr=s.log)); time.sleep(1.5)
            a += ['-com', str(modem), '-rt']
        s.procs.append(subprocess.Popen(a, stdout=s.log, stderr=s.log))
        for i in range(30):
            time.sleep(.2)
            try: s.c = socket.create_connection(('127.0.0.1', port)); break
            except OSError: pass
        s.f = s.c.makefile('r', errors='replace')
    def do(s, x):
        s.c.sendall((x + '\n').encode()); r = s.f.readline().strip()
        if not r: raise SystemExit('the emulator is gone at: ' + x)
        return r
    def text(s): return s.do('text').replace('|', '\n')
    def until(s, t, what):
        r = s.do('until %d %s' % (t, what))
        if not r.startswith('ok'): print('NOT SEEN:', what, '\n' + s.text(), flush=True)
        return r
    def pic(s, name): s.do('shot %s/%s.ppm' % (s.out, name)); png('%s/%s.ppm' % (s.out, name), '%s/%s.png' % (s.out, name))
    def go(s, *cmds):
        """keys by name; alt-x ctrl-x; 3.5 = seconds; =name: picture; 'text: typed"""
        for c in cmds:
            if isinstance(c, (int, float)): s.do('wait %d' % (c * 1000))
            elif c in KEY: s.do('key ' + KEY[c]); s.do('wait 150')
            elif re.match('(alt|ctrl)-', c):
                m, k = c.split('-'); m = '38' if m == 'alt' else '1d'
                for x in 'down ' + m, 'key %02x' % SC[k], 'up ' + m, 'wait 400': s.do(x)
            elif c[0] == '=': s.pic(c[1:])
            elif c[0] == "'": s.do('type ' + c[1:])
            else: raise SystemExit('? ' + c)
    def cmd(s, line, t=20, end='C:\\>'):
        """a command at the DOS prompt on a clean screen; its text"""
        s.go("'cls", 'enter', .5, "'" + line, 'enter')
        for n in range(t * 4):
            s.go(.25); x = s.text().rstrip().split('\n')
            if len(x) > 1 and x[-1].strip() == end: break
        else: print('NO PROMPT after', line)
        return '\n'.join(x)
    def off(s):
        s.c.close()
        while s.procs: p = s.procs.pop(); p.terminate(); p.wait(10)
