"""ppp.py : a small PPP client that talks to the notebook's modem through net.c's two rings, by the debug probe, while the PC itself
leaves COM1 alone. Shows what the modem grants a PC. ppp.py <nm> [host]
ppp.py tcp:<port> [host]: the same against ../../../pc/comtest/pppmodem.py, without a board"""
import os, struct, subprocess, sys, time, random
import socket
rx = tx = 0
if sys.argv[1][:4] == 'tcp:':
    t_ = socket.create_connection(('127.0.0.1', int(sys.argv[1][4:]))); t_.settimeout(.05)
    def take():
        global rx
        try: d = t_.recv(65536)
        except TimeoutError: return b''
        rx += len(d); return d
    def put(b):
        global tx
        tx += len(b); t_.sendall(b)
else:
    SYM = {l.split()[2]: int(l.split()[0], 16) for l in open(sys.argv[1]) if len(l.split()) == 3}
    env = dict(os.environ)
    for l in (open(os.path.expanduser('~/opt/env.sh')) if os.path.exists(os.path.expanduser('~/opt/env.sh')) else ()):
        k, v = l.strip()[7:].split('=', 1); env[k] = os.path.expandvars(v)
    oc = subprocess.Popen(['openocd', '-c', 'bindto 127.0.0.1; tcl port 16666; telnet port disabled; gdb port disabled', '-f', os.path.dirname(os.path.abspath(__file__)) + '/../../ap.cfg', '-c', 'adapter speed 8000'], env=env, stdout=open('ppp_ocd.log', 'w'), stderr=subprocess.STDOUT)
    s = None
    for i in range(50):
        time.sleep(.1)
        try: s = socket.create_connection(('127.0.0.1', 16666)); break
        except OSError: pass
    if not s: oc.terminate(); sys.exit(open('ppp_ocd.log').read()[-800:])
    def cmd(c):
        s.sendall(c.encode() + b'\x1a'); b = b''
        while not b.endswith(b'\x1a'): b += s.recv(65536)
        return b[:-1].decode()
    def rd(a, n): return [int(x, 16) for x in cmd('c0 read_memory 0x%x 32 %d' % (a, n)).split()]
    def wr(a, v): cmd('c0 write_memory 0x%x 32 {%s}' % (a, ' '.join('0x%x' % x for x in v)))
    def take():
        global rx
        r, w = rd(SYM['in_r'], 2)
        n = w - r
        if not n: return b''
        d = struct.pack('<256I', *rd(SYM['in'], 256)); o = bytes(d[(r + i) % 1024] for i in range(n)); wr(SYM['in_r'], [w]); rx += n
        return o
    def put(b):
        global tx
        tx += len(b)
        while b:
            r, w = rd(SYM['out_r'], 2); k = min(512 - (w - r), len(b))
            if not k: continue
            d = bytearray(struct.pack('<128I', *rd(SYM['out'], 128)))
            for i in range(k): d[(w + i) % 512] = b[i]
            wr(SYM['out'], struct.unpack('<128I', bytes(d))); wr(SYM['out_w'], [w + k]); b = b[k:]
def fcs(b):
    f = 0xffff
    for c in b:
        f ^= c
        for _ in range(8): f = f >> 1 ^ 0x8408 if f & 1 else f >> 1
    return f
def frame(proto, p):
    b = b'\xff\x03' + struct.pack('>H', proto) + p; b += struct.pack('<H', fcs(b) ^ 0xffff); o = b'~'
    for c in b: o += bytes([0x7d, c ^ 0x20]) if c < 32 or c in (0x7d, 0x7e) else bytes([c])
    put(o + b'~')
buf = b''; bad = 0
def frames(t):
    global buf, bad
    e = time.time() + t
    while time.time() < e:
        buf += take()
        while b'~' in buf:
            f, buf = buf.split(b'~', 1)
            if len(f) < 4: continue
            o = bytearray(); i = 0
            while i < len(f):
                if f[i] == 0x7d and i + 1 < len(f): o.append(f[i + 1] ^ 0x20); i += 2
                else: o.append(f[i]); i += 1
            if fcs(o) != 0xf0b8: bad += 1; continue
            o = bytes(o[:-2])
            if o[:2] == b'\xff\x03': o = o[2:]
            if o[0] & 1: yield o[0], o[1:]
            else: yield o[0] << 8 | o[1], o[2:]
def opts(b):
    r = []
    while len(b) >= 2 and b[1] >= 2: r.append((b[0], b[2:b[1]].hex())); b = b[b[1]:]
    return r
def negotiate(proto, mine, name):
    """mine = our options (bytes); returns them as acknowledged"""
    rid = 1; done = [0, 0]; t0 = time.time(); last = 0
    while time.time() - t0 < 25:
        if not done[0] and time.time() - last > 3: frame(proto, struct.pack('>BBH', 1, rid, 4 + len(mine)) + mine); last = time.time(); print('  we ask', opts(mine))
        for pr, p in frames(.3):
            if pr != proto: print('  (protocol %04x %s)' % (pr, p[:12].hex())); continue
            c, i, n = struct.unpack('>BBH', p[:4]); o = p[4:n]
            if c == 1: print('  modem asks', opts(o)); frame(proto, struct.pack('>BBH', 2, i, n) + o); done[1] = 1
            elif c == 2: print('  modem grants', opts(o)); done[0] = 1
            elif c in (3, 4):
                print('  modem says', 'NAK' if c == 3 else 'REJECT', opts(o)); rid += 1; last = 0
                d = dict((k, v) for k, v in opts(mine))
                for k, v in opts(o):
                    if c == 3: d[k] = v
                    else: d.pop(k, 0)
                mine = b''.join(bytes([k, len(v) // 2 + 2]) + bytes.fromhex(v) for k, v in d.items())
            else: print('  code', c, o.hex())
        if all(done): print(name, 'open'); return mine
    print(name, 'NOT open'); fin(1)
def fin(x):
    print('bytes: %d from the modem, %d to it, %d frames with a wrong checksum' % (rx, tx, bad))
    if sys.argv[1][:4] != 'tcp:':
        try: cmd('shutdown')
        except Exception: pass
        try: oc.wait(5)
        except Exception: oc.terminate()
    sys.exit(x)
def csum(b):
    b += b'\0' * (len(b) & 1); t = sum(struct.unpack('>%dH' % (len(b) // 2), b))
    while t >> 16: t = (t & 0xffff) + (t >> 16)
    return t ^ 0xffff
ME, IT = b'\x0a\0\5\2', b'\x0a\0\5\1'; ident = 1
def ip(proto, dst, p):
    global ident
    ident += 1
    h = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(p), ident, 0, 64, proto, 0, ME, dst); h = h[:10] + struct.pack('>H', csum(h)) + h[12:]
    frame(0x21, h + p)
def ips(t):
    for pr, p in frames(t):
        if pr == 0x21: yield p[9], p[12:16], p[20:struct.unpack('>H', p[2:4])[0]]
def resolve(h):
    q = struct.pack('>HHHHHH', 77, 0x100, 1, 0, 0, 0) + b''.join(bytes([len(x)]) + x.encode() for x in h.split('.')) + b'\0\0\1\0\1'
    for _ in range(3):
        ip(17, IT, struct.pack('>HHHH', 1053, 53, 8 + len(q), 0) + q)
        for pr, src, p in ips(3):
            if pr == 17 and p[8:10] == q[:2]:
                a = p[8 + len(q):]
                for _ in range(struct.unpack('>H', p[14:16])[0]):
                    ty, _, _, l = struct.unpack('>HHIH', a[2:12])
                    if ty == 1: return a[12:16]
                    a = a[12 + l:]
def get(h, addr, path):
    port = random.randrange(2000, 60000); seq, ack = random.randrange(1 << 30), 0; body = b''; t0 = time.time()
    def seg(fl, d=b'', o=b''):
        t = struct.pack('>HHIIBBHHH', port, 80, seq & 0xffffffff, ack, (20 + len(o)) // 4 << 4, fl, 700, 0, 0) + o + d
        c = csum(ME + addr + struct.pack('>HH', 6, len(t)) + t); ip(6, addr, t[:16] + struct.pack('>H', c) + t[18:])
    seg(2, b'', b'\2\4' + struct.pack('>H', 536)); up = False
    while time.time() - t0 < 25:
        for pr, src, p in ips(2):
            if pr != 6 or struct.unpack('>H', p[2:4])[0] != port: continue
            sq, ak = struct.unpack('>II', p[4:12]); fl = p[13]; d = p[(p[12] >> 4) * 4:]
            if fl & 4: return 'reset', body
            if fl & 2 and not up:
                up = True; ack = sq + 1; seq += 1
                r = ('GET %s HTTP/1.0\r\nHost: %s\r\n\r\n' % (path, h)).encode(); seg(0x18, r); seq += len(r); continue
            if sq == ack and d: body += d; ack += len(d)
            if fl & 1 and sq + len(d) == ack: ack += 1; seg(0x11); return '%.1f s' % (time.time() - t0), body
            if d: seg(0x10)
    return 'time-out', body
time.sleep(1.2); take(); put(b'AT\r'); time.sleep(.5); print('AT ->', take()); put(b'ATDT1\r'); time.sleep(.5); d = take(); print('ATDT1 ->', d)
print('LCP'); negotiate(0xc021, b'\1\4' + struct.pack('>H', 1500) + b'\2\6\0\0\0\0' + b'\5\6' + os.urandom(4) + b'\7\2\x08\2', 'LCP')
print('IPCP (address 0.0.0.0, VJ, and both name servers asked for)'); m = negotiate(0x8021, b'\2\6\0\x2d\x0f\1' + b'\3\6\0\0\0\0' + b'\x81\6\0\0\0\0' + b'\x83\6\0\0\0\0', 'IPCP')
ip(1, IT, b'\x08\0' + struct.pack('>H', csum(b'\x08\0\0\0\0\1\0\1' + b'ping')) + b'\0\1\0\1' + b'ping'); t = time.time()
print('ping 10.0.5.1:', next(('answer after %.2f s (the probe is slow)' % (time.time() - t) for pr, a, p in ips(3) if pr == 1 and p[0] == 0), 'nothing'))
st, b = get('10.0.5.1', IT, '/'); print('http://10.0.5.1/ :', st, len(b), 'bytes,', b.split(b'\r\n')[0], b'<TITLE>' in b and b.split(b'<TITLE>')[1].split(b'<')[0])
for h in sys.argv[2:] or ['example.com']:
    a = resolve(h); print(h, 'is', a and '.'.join(map(str, a)))
    if a: st, b = get(h, a, '/'); print('  http:', st, len(b), 'bytes,', b.split(b'\r\n')[0], '...', b[-60:])
frame(0xc021, struct.pack('>BBH', 5, 9, 4))
for pr, p in frames(2): print('hang-up: protocol %04x code %d' % (pr, p[0]))
time.sleep(.5); print('after it:', take(), buf[-40:]); fin(0)
