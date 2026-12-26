#!/usr/bin/env python3
"""fakeesp.py <port> <log> [modem port] : a stand-in for the notebook's ESP32 at the end of its serial line, for pcsetup (build.sh). Written after
firmware/wifi_modem/idf/main (main.cpp: linkRead, ctlSend, ctlTask, ctlStatus/Scan/Join, btTell; wifi.cpp; ble.cpp: worker): the same frames behind 10h, one task that does the requests one
after the other with a queue of four (what comes when it is full is lost), a search of the networks 2.5 s, a join 0.4 to 15.5 s, a second task for the mouse, and its detour through
"not here" on the way from one mouse to another. Modem bytes go on to <modem port> (../../../../pc/comtest/pppmodem.py or modem.py); without one, AT is answered with OK.

Port+1 takes one command a line: nets 0|3|20|45 | mice 0|1|3 | dead 0|1 (answers nothing) | paired 0|1|2|3 (none, connected, not here, needs pairing again)
| joined 0|1 | why <n> (how the next pairings end: 0 well, 1 no answer, 2 refused, 3 not a mouse) | slow <s> (a join that gets no answer) | late <ms> (every status that late, as behind a download) | move <n> (mouse frames) | show | log
The networks, the mice and the one right password are made up. The log says how long a password was and whether it was right, never what it was."""
import hashlib, queue, random, socket, sys, threading, time
port = int(sys.argv[1]); log = open(sys.argv[2], 'w', buffering=1); T0 = time.time(); mport = int(sys.argv[3]) if len(sys.argv) > 3 else 0
def note(*a): log.write('%8.3f %s\n' % (time.time() - T0, ' '.join(map(str, a))))
NETS = [(b'Kitchen', -48, 0), (b'Linden 14 Guest', -61, 1), ('Café Übung'.encode(), -72, 0)] + [(b'Thirty-two characters long, yes!', -74, 0)] + [(b'Neighbour %02d' % i, -75 - i // 2, i % 5 == 0) for i in range(4, 45)]
GOOD = '289d9a217911fc020d0f8f67288905cf6937703838f1d87b406d102ad60996ce'	# sha256 of the made-up password of session.py
MICE = [(b'bitra', -44, 1), (b'BT5.0 Mouse', -58, 1), (b'(no name)', -80, 0)]
class St: pass
s = St(); s.nets, s.mice, s.dead, s.why, s.slow, s.late = 3, 1, 0, 0, 0, 0; s.wl, s.ssid = 3, b'Kitchen'; s.bt, s.btwhy, s.saved, s.target = 3, 0, b'Old mouse', b''; s.lost = 0
conn = None; wl = threading.Lock(); ctlq = queue.Queue(4); btq = queue.Queue(8); found = []
def out(b):
    with wl:
        if conn and not s.dead:
            try: conn.sendall(b)
            except OSError: pass
def ctl(b): out(b'\x10\x02' + bytes([len(b)]) + b)
def put(f):
    try: ctlq.put_nowait(f)
    except queue.Full: s.lost += 1; note('QUEUE FULL, lost:', f[:1], len(f))
def status():
    up = s.wl == 3; ctl(b's' + bytes([s.wl, 256 - 52 if up else 0]) + (bytes([192, 168, 1, 77]) if up else bytes(4)) + (bytes([len(s.ssid)]) + s.ssid if up else b'\0'))
def btstatus():
    mine = s.bt != 2 and (s.bt != 4 or s.btwhy == 4); n = s.saved if mine else s.target or s.saved
    ctl(b'b' + bytes([s.bt, s.btwhy, 256 - 50 if s.bt == 3 else 0, len(n)]) + n)
def lst(k, v, extra):
    if not v: ctl(k + b'\0\0')
    for i, (n, r, e) in enumerate(v): ctl(k + bytes([i, len(v), 256 + r, e, len(n)]) + n)
def ctltask():
    while True:
        f = ctlq.get()
        if s.dead: continue
        c = f[:1]
        if c == b'S': time.sleep(s.late / 1000); status()
        elif c == b'C': note('search networks'); time.sleep(2.5); lst(b'c', NETS[:min(s.nets, 40)], 0)
        elif c == b'J':
            a = f[1]; ss = f[2:2 + a]; b = f[2 + a]; pw = f[3 + a:3 + a + b]; assert len(f) == 3 + a + b
            net = next((n for n in NETS[:s.nets] if n[0] == ss), None); s.wl = 6; good = net and (net[2] and not b or hashlib.sha256(pw).hexdigest() == GOOD); time.sleep(.4)
            if s.slow: time.sleep(15); s.wl = 6
            elif not net: time.sleep(6); s.wl = 1
            elif good: time.sleep(1.8); s.wl = 3; s.ssid = ss
            else: time.sleep(3); s.wl = 4
            note('join', ss, 'password of', b, 'bytes', 'right' if good else 'wrong', '-> status', s.wl); status()
        elif c == b'F': s.wl = 6; s.ssid = b''; time.sleep(.2); note('network forgotten'); status()
        elif c == b'B':
            if f[1:2] == b's': btstatus()
            elif f[1:2] == b'r': lst(b'd', found, 0)
            elif f[1:2] in b'cpf': btq.put(f[1:])
def bttask():
    global found
    ch = lambda: put(b'Bs')
    while True:
        f = btq.get()
        if f[:1] == b'c': note('search mice'); time.sleep(6); found = MICE[:s.mice]; put(b'Br')
        elif f[:1] == b'p':
            if f[1] >= len(found): note('pair: no such mouse'); continue
            s.target = found[f[1]][0]; note('pair', s.target)
            if s.bt == 3: time.sleep(.5); drop = True
            else: drop = False
            s.bt, s.btwhy = 2, 0; ch()
            if drop: time.sleep(.05); s.bt = 1; ch()	# EV_GONE of the old one, handled after the new one was asked for
            if s.why == 1: time.sleep(10); s.bt, s.btwhy = 4, 1; ch(); continue
            time.sleep(1); s.bt = 2; ch(); time.sleep(1.5)
            if s.why: s.bt, s.btwhy = 4, s.why
            else: s.bt, s.saved = 3, s.target
            ch(); note('pairing ended', s.bt, s.btwhy)
        elif f[:1] == b'f': time.sleep(.3); s.bt, s.btwhy, s.saved = 0, 0, b''; note('mouse forgotten'); ch()
def control():
    l = socket.socket(); l.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); l.bind(('127.0.0.1', port + 1)); l.listen(1)
    while True:
        c, _ = l.accept()
        for x in c.makefile('r'):
            w = x.split(); r = 'ok'; note('#', x.strip())
            if w[0] in ('nets', 'mice', 'dead', 'why', 'slow', 'late'): setattr(s, w[0], int(w[1]))
            elif w[0] == 'paired': s.bt, s.btwhy, s.saved = {0: (0, 0, b''), 1: (3, 0, b'Old mouse'), 2: (1, 0, b'Old mouse'), 3: (4, 4, b'Old mouse')}[int(w[1])]; put(b'Bs')
            elif w[0] == 'joined': s.wl, s.ssid = (3, b'Kitchen') if w[1] == '1' else (6, b'')
            elif w[0] == 'move':
                for i in range(int(w[1])): ctl(b'm\0\1\0\1\0'); time.sleep(.008)
            elif w[0] == 'show': r = 'wifi %d %r mouse %d %d %r, lost %d' % (s.wl, s.ssid, s.bt, s.btwhy, s.saved, s.lost)
            c.sendall((r + '\n').encode())
def link():
    global conn
    l = socket.socket(); l.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); l.bind(('127.0.0.1', port)); l.listen(1); print('ready', flush=True)
    while True:
        c, _ = l.accept(); c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); conn = c; note('connected'); m = None
        if mport:
            m = socket.create_connection(('127.0.0.1', mport)); m.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            def back(m=m):
                while True:
                    d = m.recv(4096)
                    if not d: return
                    out(d.replace(b'\x10', b'\x10\x10'))
            threading.Thread(target=back, daemon=True).start()
        st = 0; f = b''; n = 0
        while True:
            d = c.recv(4096)
            if not d: break
            o = bytearray()
            for x in d:			# linkRead()
                if st == 0:
                    if x == 16: st = 1
                    else: o.append(x)
                elif st == 1:
                    st = 0
                    if x == 16: o.append(16)
                    elif x == 2: st = 2
                elif st == 2: n = x; f = b''; st = 3 if x else 0
                else:
                    f += bytes([x])
                    if len(f) == n: put(f); st = 0
            if s.dead: continue
            if m and o: m.sendall(bytes(o))
            elif o and b'\r' in o: out(b'\r\nOK\r\n')
        note('gone'); conn = None
        if m: m.close()
for t in ctltask, bttask, control: threading.Thread(target=t, daemon=True).start()
link()
