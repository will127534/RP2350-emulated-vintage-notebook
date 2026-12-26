"""simtest.py [names] (in the folder of simbench, hd.img = a bootable disk image): the tests of the USB part that need no hands and no notebook. See sim.c."""
import os, socket, struct, subprocess, sys, time
P, C = 7110, 7111
class Link:
    def __init__(s, port):
        for _ in range(100):
            try: s.s = socket.create_connection(('127.0.0.1', port)); break
            except OSError: time.sleep(0.1)
        s.s.settimeout(70); s.f = s.s.makefile('r')
    def __call__(s, c): s.s.sendall((c + '\n').encode()); return s.f.readline().rstrip('\n')
class Pc:
    def __init__(s, stick=None):
        subprocess.run(['cp', '--reflink=auto', 'hd.img', 'hdt.img'], check=True)
        e = dict(os.environ, SIM_PORT=str(C)); e.pop('STICK', None)
        if stick: e['STICK'] = stick
        s.p = subprocess.Popen(['./simbench', '-p', str(P), '-rt', '-c', '-vga', '../../vgabios.bin', '-hda', 'hdt.img'], env=e, stdout=open('run.log', 'w'), stderr=subprocess.STDOUT)
        s.x = Link(P); s.u = Link(C)
    def see(s, t, n=20): return s.x('until %d %s' % (n, t)).startswith('ok')
    def type(s, t): s.x('type ' + t)
    def text(s): return s.x('text')
    def cmd(s, t, n=60):	# a DOS command, until the prompt is back
        s.type('cls\\n'); s.x('wait 200'); s.type(t + '\\n'); s.x('wait 300')
        for _ in range(n * 4):
            if s.text().rstrip('|').endswith(':\\>'): break
            s.x('wait 250')
        return s.text()
    def stat(s, k):		# a number behind a word of the state line
        t = s.u('stat').replace(',', ' ').replace(';', ' '); i = t.split(k, 1)[1].split()[0]; return int(i.split('/')[0])
    def end(s): s.p.kill(); s.p.wait()
def readfile(img, name):	# a file from the root of the stick's partition, or None
    f = open(img, 'rb'); rd = lambda l, n=1: (f.seek(l * 512), f.read(n * 512))[1]
    m = rd(0); st = struct.unpack_from('<I', m, 454)[0]; b = rd(st)
    spc, res, nf, nr, ts, _, spf = struct.unpack_from('<BHBHHBH', b, 13); ts = ts or struct.unpack_from('<I', b, 32)[0]
    f32 = not spf
    if f32: spf = struct.unpack_from('<I', b, 36)[0]
    root = st + res + nf * spf; data = root + nr // 16; n = (ts - (data - st)) // spc; fat = rd(st + res, spf)
    nxt = (lambda c: struct.unpack_from('<I', fat, 4 * c)[0] & 0xfffffff) if f32 else (lambda c: (struct.unpack_from('<H', fat, c * 3 // 2)[0] >> (c & 1) * 4) & 0xfff) if n < 4085 else (lambda c: struct.unpack_from('<H', fat, 2 * c)[0])
    lim = n + 2
    def chain(c):
        while 1 < c < lim: yield rd(data + (c - 2) * spc, spc); c = nxt(c)
    d = b''.join(chain(struct.unpack_from('<I', b, 44)[0])) if f32 else rd(root, nr // 16)
    b8, _, e = name.upper().partition('.'); w = (b8.ljust(8) + e.ljust(3)).encode()
    for o in range(0, len(d), 32):
        if d[o:o + 11] == w: h, = struct.unpack_from('<H', d, o + 20); l, s = struct.unpack_from('<HI', d, o + 26); return b''.join(chain(l | (h << 16 if f32 else 0)))[:s]
bad = 0
def ok(what, c, more=''):
    global bad; bad += not c
    print('  %s %s %s' % ('ok    ' if c else 'FAILED', what, more), flush=True)
def fresh(n): subprocess.run(['cp', '--sparse=always', n + '.img', 't.img'], check=True); return 't.img'
BIG = open('big.txt', 'rb').read()

def t_types():
    for n in ('s32m', 's512', 's2g', 's8g', 's32g', 'snone'):
        i = fresh(n); q = Pc(i); q.see('C:\\>'); t = q.cmd('dir d:')
        if n == 'snone': ok('%s: no partition table: no drive D:, and the PC starts' % n, 'BIG' not in t, t[-60:]); q.end(); continue
        ok('%s: directory' % n, 'BIG      TXT' in t, t[-60:])
        q.cmd('copy d:\\big.txt c:\\'); q.cmd('copy c:\\big.txt d:\\b2.txt'); q.cmd('copy d:\\hello.txt d:\\h2.txt'); q.cmd('del d:\\hello.txt')
        q.x('wait 500'); q.end()
        ok('%s: 349 KB to C: and back, a small copy, a deleted file' % n, readfile(i, 'B2.TXT') == BIG and readfile(i, 'H2.TXT') == b'hello from the stick\n' and readfile(i, 'HELLO.TXT') is None)
def t_pull():
    i = fresh('s512'); q = Pc(i); q.see('C:\\>'); q.u('speed 64')
    q.type('copy d:\\big.txt c:\\x.txt\\n'); q.x('wait 1000'); q.u('pull 2'); r = q.see('bort', 20); t = q.text()
    ok('pulled out while reading: DOS says so', r, t[-90:]); q.type('a'); q.x('wait 500'); q.type('\\n')
    ok('and goes on', q.see('C:\\>', 10)); q.u('speed 0'); q.x('wait 5500')
    q.u('plug 2 stick t.img'); q.x('wait 1500'); m = q.stat('mode'); t = q.cmd('dir d:\\*.txt'); ok('back after more than 5 s: can be read', m == 2 and 'BIG' in t, 'mode %d' % m)
    q.type('copy c:\\autoexec.bat d:\\\\n'); ok('but not written', q.see('bort', 10), q.text()[-80:]); q.type('a'); q.x('wait 500')
    if ':\\>' not in q.text()[-6:]: q.type('a'); q.x('wait 500')
    q.u('plug 2 stick s2g.img'); q.x('wait 1500'); m = q.stat('mode'); ok('another stick is refused', m == 3, 'mode %d' % m)
    q.x('reset'); q.x('wait 1000'); q.see('C:\\>'); t = q.cmd('dir d:'); ok('after a restart of the PC it is D:', 'BIG' in t and q.stat('mode') == 1, t[-50:])
    q.end()
    i = fresh('s512'); q = Pc(i); q.see('C:\\>'); q.cmd('dir d:'); q.u('pull 2'); q.x('wait 1500'); q.u('plug 2 stick t.img'); q.x('wait 1200')
    m = q.stat('mode'); q.cmd('copy c:\\autoexec.bat d:\\'); q.x('wait 300'); q.end(); ok('back within 5 s: as before', m == 1 and readfile(i, 'AUTOEXEC.BAT'), 'mode %d' % m)
def t_hang():
    i = fresh('s512'); q = Pc(i); q.see('C:\\>'); q.cmd('dir d:'); q.u('hang 1'); q.type('copy d:\\big.txt c:\\\\n'); r = q.see('bort', 40)
    ok('a stick that stops answering: an error, not a standstill', r, 'timeouts %d, longest %d ms' % (q.stat('timeouts'), q.stat('max'))); q.u('hang 0'); q.type('a'); q.x('wait 2500')
    ok('the port was switched off and on, and the stick is back', q.stat('again') >= 1 and q.stat('state') == 2)
    q.u('attention 2'); t = q.cmd('type d:\\hello.txt'); ok('one refused command is asked again', 'hello' in t and q.stat('retries') >= 1, 'retries %d' % q.stat('retries')); q.end()
def t_hid():
    q = Pc(); q.see('C:\\>'); q.u('plug 1 kbd'); q.u('plug 3 mouse'); q.x('wait 2500')
    for c in 'dir': k = '%02x' % (ord(c) - 93); q.u('key 1 0 ' + k); q.x('wait 40'); q.u('key 1 0 0'); q.x('wait 40')
    q.u('key 1 0 58'); q.x('wait 40'); q.u('key 1 0 0'); ok('dir and the number pad\'s Enter from a USB keyboard', q.see('bytes free', 10))
    a = q.stat('buttons')
    for b in (1, 3, 2, 0, 4, 0): q.u('mouse 3 10 0 %d' % b)
    q.x('wait 400'); ok('mouse: three buttons and movement', q.stat('buttons') == a + 3 and q.stat('moved') == 60 * 420 // 256, q.u('stat').split('keys')[1])
    q.u('key 1 0 04'); q.x('wait 60'); q.u('pull 1'); q.x('wait 300'); s = q.u('stat').split('keys ')[1].split(',')[0].split('/'); ok('pulled out with a key down: the key is let go', s[0] == s[1], str(s))
    q.u('key 3 0 0'); q.u('plug 1 both'); q.x('wait 1200'); q.x('type \\n'); k = q.stat('keys'); q.u('key 1 0 05'); q.u('key 1 0 0'); q.u('mouse 1 5 5 0'); q.x('wait 200'); ok('one plug with keyboard and mouse', q.stat('keys') == k + 1, q.u('stat').split('devices')[1][:80])
    q.u('plug 2 kbd'); q.x('wait 1200'); q.u('key 2 0 39'); q.u('key 2 0 0'); q.x('wait 500'); ok('Caps Lock: the lamps of both keyboards', q.stat('lamps') >= 3, 'sent %d' % q.stat('lamps'))
    q.end()
def t_plug():
    import random; random.seed(3); q = Pc(); q.see('C:\\>')
    for n in range(150):
        c = random.choice(['plug %d kbd', 'plug %d mouse', 'plug %d both', 'plug %d stick s512.img', 'pull %d', 'pull %d', 'pullat 1 ' + str(random.randint(1, 60)), 'pullat 2 ' + str(random.randint(1, 60))])
        q.u(c % random.randint(1, 3) if '%' in c else c)
        time.sleep(random.choice([0.002, 0.02, 0.1, 0.3, 0.7]))
    q.u('pullat 1 0'); s = q.u('stat')
    for p in (1, 2, 3): q.u('pull %d' % p)
    q.x('wait 12000'); q.u('plug 1 kbd'); q.x('wait 1500'); k = q.stat('keys'); q.u('key 1 0 04'); q.u('key 1 0 0'); q.x('wait 200'); ok('150 random plugs and pulls, then a keyboard works', q.stat('keys') == k + 1, q.u('stat')[:330]); q.end()
def t_cut():
    q = Pc(); q.see('C:\\>'); q.u('plug 1 kbd'); q.u('cut 60'); [q.x('wait 5000') for _ in range(16)]; k = q.stat('keys'); q.u('key 1 0 04'); q.u('key 1 0 0'); q.x('wait 200')
    ok('60 times the whole port gone in the middle of things, then the keyboard works', q.stat('keys') == k + 1, q.u('stat')[:330])
    q.u('plug 2 dead'); q.x('wait 9000'); q.u('plug 3 mouse'); q.x('wait 1500'); s = q.u('stat').split('devices')[1]; ok('a device that attaches and never answers does not keep the next one out', '/50300/82' in s, s[:90])
    q.end()
T = dict(types=t_types, pull=t_pull, hang=t_hang, hid=t_hid, plug=t_plug, cut=t_cut)
for n in sys.argv[1:] or T: print(n, flush=True); T[n]()
print('ALL OK' if not bad else '%d FAILED' % bad)
