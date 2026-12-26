#!/usr/bin/env python3
"""pppmodem.py <port> <log> : modem.py with a call behind it: ATD.. gives CONNECT and then PPP, with what the notebook's modem grants
(own 10.0.5.1, the PC 10.0.5.2, no name server by IPCP, no VJ, async map 000A0000, silent until the PC speaks). The PC's TCP connections end here and go on
through ordinary sockets of this program, name look-ups to 10.0.5.1 go to the machine's own resolver. No network setting of the Pi is touched, no root.
http://10.0.5.1/ is a small page. Differences from the real one: port 80 passes unfiltered, port 443 without TLS added, ping only of 10.0.5.1."""
import os, random, select, socket, struct, sys, time
GW, PC = bytes([10, 0, 5, 1]), bytes([10, 0, 5, 2])
PAGE = b'HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n<HTML><HEAD><TITLE>Modem</TITLE></HEAD><BODY><H2>It works</H2><P>The page of the test modem.</P></BODY></HTML>\r\n'
log = open(sys.argv[2], 'w', buffering=1)
def note(*a): log.write('%.2f ' % (time.time() - T0) + ' '.join(map(str, a)) + '\n')
T0 = time.time()
def resolver():
    for l in open('/etc/resolv.conf'):
        w = l.split()
        if len(w) > 1 and w[0] == 'nameserver' and ':' not in w[1]: return w[1]
    return '127.0.0.1'
def fcs(b):
    f = 0xffff
    for c in b: f = f >> 8 ^ TAB[(f ^ c) & 255]
    return f
TAB = []
for i in range(256):
    v = i
    for _ in range(8): v = v >> 1 ^ 0x8408 if v & 1 else v >> 1
    TAB.append(v)
def csum(b):
    b += b'\0' * (len(b) & 1); t = sum(struct.unpack('>%dH' % (len(b) // 2), b))
    while t >> 16: t = (t & 0xffff) + (t >> 16)
    return t ^ 0xffff
def opts(b):
    r = []
    while len(b) >= 2 and 2 <= b[1] <= len(b): r.append((b[0], b[2:b[1]])); b = b[b[1]:]
    return r
def pack(o): return b''.join(bytes([k, len(v) + 2]) + v for k, v in o)

class Tcp:
    """one connection of the PC, ended here"""
    def __init__(s, call, key, dst, port, seq, mss):
        s.call, s.key, s.dst, s.port, s.mss = call, key, dst, port, min(mss, int(os.environ.get('MSS', 536)))	# the real one holds every connection to 536 as well (proxy.cpp)
        s.rcv = seq + 1 & 0xffffffff; s.una = s.nxt = random.randrange(1 << 31); s.win = 0; s.out = b''; s.state = 'connecting'; s.eof = s.fin = s.pcfin = False; s.t = time.time(); s.up = b''; s.n = [0, 0]
        if dst == GW: s.sock = None; s.state = 'syn'; s.send(0x12, b'', syn=True); return
        s.sock = socket.socket(); s.sock.setblocking(False); s.sock.connect_ex(('127.0.0.1' if dst == bytes([10, 0, 5, 9]) else socket.inet_ntoa(dst), port))	# 10.0.5.9: the machine this runs on, for services of a test
    def send(s, fl, d=b'', syn=False, seq=None):
        o = struct.pack('>BBH', 2, 4, 1460) if syn else b''
        w = max(0, 8192 - len(s.up))
        h = struct.pack('>HHIIBBHHH', s.port, s.key[0], (s.nxt if seq is None else seq) & 0xffffffff, s.rcv, (20 + len(o)) // 4 << 4, fl, w, 0, 0) + o + d
        s.call.ip(6, s.dst, h[:16] + struct.pack('>H', csum(s.dst + PC + struct.pack('>HH', 6, len(h)) + h)) + h[18:])
    def connected(s): s.state = 'syn'; s.send(0x12, b'', syn=True); s.t = time.time()
    def push(s):
        """what the window lets out"""
        while s.state == 'open':
            off = s.nxt - s.una & 0xffffffff
            if s.fin: break
            d = s.out[off:off + min(s.mss, max(0, s.win - off))]
            if d: s.send(0x18, d); s.nxt += len(d); s.t = time.time()
            elif s.eof and off == len(s.out): s.send(0x11); s.nxt += 1; s.fin = True; s.t = time.time()
            else: break
    def seg(s, p):
        sq, ak = struct.unpack('>II', p[4:12]); fl = p[13]; d = p[(p[12] >> 4) * 4:]; s.win = struct.unpack('>H', p[14:16])[0]
        if fl & 4: return s.close('reset by the PC')
        if s.state == 'connecting': return
        if s.state == 'syn':
            if fl & 2: return s.send(0x12, b'', syn=True)
            if not fl & 16: return
            s.state = 'open'; s.una += 1; s.nxt = s.una
        if fl & 16:
            k = ak - s.una & 0xffffffff
            if 0 < k <= (s.nxt - s.una & 0xffffffff):
                if s.fin and k > len(s.out): s.out = b''; s.una += k; s.t = time.time(); s.finacked = True
                else: s.out = s.out[k:]; s.una += k; s.t = time.time()
        if d or fl & 1:
            if sq == s.rcv:
                s.rcv = s.rcv + len(d) & 0xffffffff; s.up += d; s.n[0] += len(d)
                if fl & 1: s.rcv = s.rcv + 1 & 0xffffffff; s.pcfin = True
                if s.sock is None and b'\r\n\r\n' in s.up: s.out += PAGE; s.eof = True; s.up = b''
            s.send(0x10)
        s.push()
        if s.pcfin and s.sock is None: s.eof = True; s.push()
        if s.pcfin and s.fin and s.una == s.nxt: s.close('done')
    def close(s, why):
        note('tcp', socket.inet_ntoa(s.dst), s.port, why, 'up %d down %d' % tuple(s.n)); s.state = 'closed'
        if s.sock: s.sock.close(); s.sock = None
        s.call.conn.pop(s.key, None)
    def tick(s):
        if s.state in ('syn', 'open') and s.una != s.nxt and time.time() - s.t > 2 or s.state == 'syn' and time.time() - s.t > 2:
            s.t = time.time(); s.call.resent += 1; note('tcp', s.port, 'sent again from', s.una & 0xffff, 'window', s.win, 'waiting', len(s.out))
            if s.state == 'syn': return s.send(0x12, b'', syn=True)
            s.nxt = s.una; s.fin = False; s.win = max(s.win, 1); s.push()

class Call:
    def __init__(s, wire): s.wire, s.conn, s.udp, s.buf, s.accm, s.lcp, s.asked, s.ident, s.bad, s.resent = wire, {}, {}, b'', True, [0, 0], 0, 0, 0, 0; s.over = False; s.ns = resolver()
    def frame(s, proto, p):
        b = b'\xff\x03' + struct.pack('>H', proto) + p; b += struct.pack('<H', fcs(b) ^ 0xffff); o = bytearray(b'~')
        for c in b:
            if c in (0x7d, 0x7e, 0x11, 0x13) or c < 32 and (s.accm or proto == 0xc021): o += bytes([0x7d, c ^ 32])
            else: o.append(c)
        s.wire(bytes(o + b'~'))
    def ip(s, proto, src, p):
        s.ident += 1
        h = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(p), s.ident & 0xffff, 0, 64, proto, 0, src, PC)
        s.frame(0x21, h[:10] + struct.pack('>H', csum(h)) + h[12:] + p)
    def cp(s, proto, p, ours, judge):
        """LCP and IPCP alike: grant, correct or refuse what the PC asks, and ask for ours once"""
        c, i, n = struct.unpack('>BBH', p[:4]); o = p[4:n]; name = {0xc021: 'LCP', 0x8021: 'IPCP'}[proto]
        if c == 1:
            rej, nak = judge(opts(o)); r = (4, rej) if rej else (3, nak) if nak else (2, opts(o)); d = pack(r[1])
            note(name, 'PC asks', [(k, v.hex()) for k, v in opts(o)], '->', {2: 'granted', 3: 'corrected', 4: 'refused'}[r[0]], [(k, v.hex()) for k, v in r[1]] if r[0] > 2 else '')
            if not s.asked & (1 if proto == 0xc021 else 2): s.asked |= 1 if proto == 0xc021 else 2; s.frame(proto, struct.pack('>BBH', 1, 1, 4 + len(ours)) + ours)
            s.frame(proto, struct.pack('>BBH', r[0], i, 4 + len(d)) + d)
            if proto == 0xc021 and r[0] == 2: s.accm = any(k == 2 and v[:2] != b'\0\x0a' for k, v in opts(o)) or not any(k == 2 for k, v in opts(o))
        elif c == 2: note(name, 'PC grants ours')
        elif c in (3, 4): note(name, 'PC does not take', [(k, v.hex()) for k, v in opts(o)]); s.frame(proto, struct.pack('>BBH', 1, 2, 4))
        elif c == 5: s.frame(proto, struct.pack('>BBH', 6, i, 4)); note(name, 'PC hangs up'); s.over = proto == 0xc021
        elif c == 9: s.frame(proto, struct.pack('>BBH', 10, i, n) + b'\0\0\0\0' + p[8:n])
    def data(s, d):
        s.buf += d
        while b'~' in s.buf:
            f, s.buf = s.buf.split(b'~', 1)
            if len(f) < 4: continue
            o = bytearray(); i = 0
            while i < len(f):
                if f[i] == 0x7d and i + 1 < len(f): o.append(f[i + 1] ^ 32); i += 2
                else: o.append(f[i]); i += 1
            if fcs(o) != 0xf0b8: s.bad += 1; note('frame with a wrong checksum,', len(f), 'bytes', f.hex()); continue
            o = bytes(o[:-2]); o = o[2:] if o[:2] == b'\xff\x03' else o
            pr, p = (o[0], o[1:]) if o[0] & 1 else (o[0] << 8 | o[1], o[2:])
            if pr == 0xc021: s.cp(pr, p, b'\2\6\0\x0a\0\0' + b'\5\6' + os.urandom(4), lambda q: ([x for x in q if x[0] not in (1, 2, 5, 7, 8)], [(2, b'\0\x0a\0\0')] if any(k == 2 and v[1] & 10 != 10 for k, v in q) else []))
            elif pr == 0x8021: s.cp(pr, p, b'\3\6' + GW, lambda q: ([x for x in q if x[0] != 3], [(3, PC)] if any(v != PC for k, v in q) else []))
            elif pr == 0x21: s.packet(p)
            else: note('protocol %04x refused' % pr); s.frame(0xc021, struct.pack('>BBHH', 8, 9, 6 + len(p), pr) + p)
    def packet(s, p):
        n = struct.unpack('>H', p[2:4])[0]; pr, dst = p[9], p[16:20]; q = p[(p[0] & 15) * 4:n]
        if pr == 1 and dst == GW and q[0] == 8: r = b'\0\0\0\0' + q[4:]; s.ip(1, GW, r[:2] + struct.pack('>H', csum(r)) + r[4:]); note('ping')
        elif pr == 17 and dst == GW and q[2:4] == b'\0\x35':
            u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.sendto(q[8:], (s.ns, 53)); s.udp[u] = (q[:2], time.time())
        elif pr == 6:
            sp, dp, sq = struct.unpack('>HHI', q[:8]); key = (sp, dst, dp); c = s.conn.get(key)
            if q[13] & 2 and not q[13] & 16 and (not c or c.rcv != (sq + 1 & 0xffffffff)):
                mss = next((struct.unpack('>H', v)[0] for k, v in opts(q[20:(q[12] >> 4) * 4]) if k == 2), 536); note('tcp', socket.inet_ntoa(dst), dp, 'opened, mss', mss); s.conn[key] = Tcp(s, key, dst, dp, sq, mss)
            elif c: c.seg(q)
            elif not q[13] & 4: h = struct.pack('>HHIIBBHHH', dp, sp, struct.unpack('>I', q[8:12])[0], 0, 0x50, 4, 0, 0, 0); s.ip(6, dst, h[:16] + struct.pack('>H', csum(dst + PC + struct.pack('>HH', 6, 20) + h)) + h[18:])
        else: note('packet dropped, protocol', pr, 'to', socket.inet_ntoa(dst))
    def socks(s):
        r = list(s.udp) + [c.sock for c in s.conn.values() if c.sock and c.state == 'open' and not c.eof and len(c.out) < 16384]
        w = [c.sock for c in s.conn.values() if c.sock and (c.state == 'connecting' or c.up)]
        return r, w
    def work(s, r, w):
        for u in r:
            if u in s.udp:
                port, _ = s.udp.pop(u); d = u.recv(1500); u.close(); s.ip(17, GW, b'\0\x35' + port + struct.pack('>HH', 8 + len(d), 0) + d); note('name look-up answered')
        for c in list(s.conn.values()):
            if c.sock in w and c.state == 'connecting':
                e = c.sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                if e: c.send(0x14); c.close(os.strerror(e)); continue
                c.connected()
            elif c.sock and c.sock in w and c.up: k = c.sock.send(c.up); c.up = c.up[k:]
            if c.sock and c.sock in r:
                try: d = c.sock.recv(4096)
                except OSError: d = b''
                c.n[1] += len(d); c.out += d; c.eof = not d; c.push()
            if c.pcfin and c.sock and not c.up and c.state == 'open' and not c.eof:
                try: c.sock.shutdown(socket.SHUT_WR)
                except OSError: pass
            c.tick()
        for u, (_, t) in list(s.udp.items()):
            if time.time() - t > 10: s.udp.pop(u); u.close()

ls = socket.socket(); ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); ls.bind(('127.0.0.1', int(sys.argv[1]))); ls.listen(1); print('ready', flush=True)
while True:
    s, _ = ls.accept(); s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); note('connected'); call = None; line = b''; last = time.time(); echo = True
    while True:
        r, w = call.socks() if call else ([], [])
        r, w, _ = select.select([s] + r, w, [], .2)
        if call: call.work(r, w)
        if s in r:
            d = s.recv(4096)
            if not d: note('gone'); break
            if time.time() - last > 1: time.sleep(.005); d += s.recv(4096) if select.select([s], [], [], 0)[0] else b''	# net.c lets the first bytes after a pause go together
            if call and time.time() - last > 1 and d[:2].upper() == b'AT': note('AT after a quiet second: call over'); call = None	# as main.cpp
            last = time.time()
            if not call and not line and d[:1] == b'~': note('packets without a call: PPP starts, as main.cpp does'); call = Call(s.sendall)
            if call: call.data(d)
            else:
                for c in d:
                    if echo: s.sendall(bytes([c]))
                    if c in (8, 127): line = line[:-1]
                    elif c != 13: line += bytes([c]) if c >= 32 else b''
                    else:
                        t = line.decode('latin1').upper(); line = b''; note('<', t)
                        if t[:3] == 'ATD': s.sendall(b'\r\nCONNECT 57600\r\n'); call = Call(s.sendall)
                        elif t[:2] == 'AT':
                            if t[2:4] == 'E0': echo = False
                            elif t[2:3] == 'Z': echo = True
                            s.sendall((b'\r\nNotebook Wi-Fi modem (test, with PPP), Wi-Fi connected, 10.9.8.7' if 'I' in t[2:] else b'') + b'\r\nOK\r\n')
        if call and call.over: note('call over; %d bad frames, %d sent again' % (call.bad, call.resent)); s.sendall(b'\r\nNO CARRIER\r\n'); call = None
    s.close()
