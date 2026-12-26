#!/usr/bin/env python3
"""modem.py <port> <log> : a fake modem for pcbench_com's COM1, answering as wifi_modem's main.cpp does (AT, ATI, echo, results).
A line `GO' starts the test of COMT.COM: 16,384 random bytes out as fast as they are taken, each expected back.
ATD is answered with CONNECT and a line-by-line echo ("you said: ..."), so that both ways can be tried by hand; AT after a quiet second ends it.
`ATT<n>' sends n numbered lines (a burst for the terminal)."""
import random, socket, sys, time
log = open(sys.argv[2], 'w', buffering=1)
ls = socket.socket(); ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); ls.bind(('127.0.0.1', int(sys.argv[1]))); ls.listen(1); print('ready', flush=True)
while True:
    s, _ = ls.accept(); s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); log.write('--- connected\n')
    echo = True; line = b''; call = False; last = time.time(); ri = ro = 0
    def send(b):
        global ro
        ro += len(b); s.sendall(b)
    while True:
        d = s.recv(4096)
        if not d: log.write('--- gone; %d in, %d out\n' % (ri, ro)); break
        ri += len(d)
        if call and time.time() - last > 1 and d[:2].upper() in (b'AT', b'A'): call = False
        last = time.time()
        for c in d:
            if echo and not (line + bytes([c])).startswith(b'GO') and (line or c != 71): send(bytes([c]))
            if len(line) > 126 and c != 13: continue
            if c in (8, 127): line = line[:-1]
            elif c != 13:
                if c >= 32: line += bytes([c])
            else:
                t = line.decode('latin1').upper(); line, raw = b'', line
                log.write('%.3f < %r\n' % (time.time(), raw))
                if call: send(b'\r\nyou said: ' + raw + b'\r\n')
                elif t == 'GO':
                    rnd = random.Random(1); data = bytes(rnd.randrange(256) for _ in range(16384)); got = b''; t0 = time.time()
                    import threading
                    threading.Thread(target=send, args=(data,)).start()
                    while len(got) < len(data):
                        g = s.recv(4096)
                        if not g: break
                        got += g
                    ri += len(got)
                    log.write('GO: %d back, %s, sum %04X, %.2f s\n' % (len(got), 'all equal' if got == data else 'DIFFERENT', sum(data) & 0xffff, time.time() - t0))
                elif t.startswith('ATE'): echo = t[3:4] != '0'; send(b'\r\nOK\r\n')
                elif t.startswith('ATI'): send(b'\r\nNotebook Wi-Fi modem (fake), Wi-Fi connected, 10.9.8.7\r\nOK\r\n')
                elif t.startswith('ATD'): send(b'\r\nCONNECT 57600\r\n'); call = True
                elif t.startswith('ATT'):
                    for i in range(int(t[3:] or 100)): send(b'%05d abcdefghijklmnopqrstuvwxyz\r\n' % i)
                    send(b'OK\r\n')
                elif t.startswith('AT'): send(b'\r\nOK\r\n')
    s.close()
