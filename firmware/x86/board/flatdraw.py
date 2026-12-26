"""flatdraw.py [rounds]: drawing in WIN /3 with the flat path off and on: keys and pointer moves through input_test, times from the machine's own log of picture changes;
after each action the guest's memory, the frame and the driver's picture must be the same"""
import re, subprocess, sys, time
sys.argv, rounds = ['pc.py', 'ram', 'none'], int(sys.argv[1]) if len(sys.argv) > 1 else 3
exec(open('pc.py').read())
def key(k, *m):
    HID = dict(space=0x2c, enter=0x28, esc=0x29, down=0x51, pgdn=0x4e, f4=0x3d); HID.update({chr(97 + i): 4 + i for i in range(26)}); HID.update({'.': 0x37})
    wr(SYM['input_test'] + 4, [1, sum(dict(ctrl=1, shift=2, alt=4)[x] for x in m), HID[k]]); wr(SYM['input_test'], [1])
def typed(s):
    for c in s: key({' ': 'space'}.get(c, c)); time.sleep(0.05)
def events():
    wr(SYM['D'] + 6 * 4, [0]); return
def last_burst():
    """ms from the first change since events() to the last one before 100 ms of quiet (a blinking caret comes later)"""
    time.sleep(0.4); d = D(); v = rd(SYM['ev'], 8 * d['n_ev']) if d['n_ev'] else []; e = [v[i:i + 8] for i in range(0, len(v), 8)]
    k = next((i for i in range(len(e)) if e[i][0] == 3), None)
    if k is None: return None
    end = next((x[1] for x in e[k + 1:] if x[0] == 4), rd(SYM['last_us'], 1)[0])
    return (end - e[k][1]) / 1e3
checks = [0, 0, 0]
RDW = 'proc rdw {a n} { while {$n > 0} { set k [expr {$n > 128 ? 128 : $n}]; echo "W [c0 read_memory $a 32 $k]"; incr a [expr {$k * 4}]; incr n [expr {-$k}] } }'
def look(y0=0, y1=599, x0=0, x1=99):
    """guest's memory, frame and driver's picture in one go: lines y0..y1 and, of the driver's picture, byte columns x0..x1; the places (line, byte) that are not the same"""
    n, m, o = (y1 - y0 + 1) * 25, (x1 - x0 + 1) * 150, x0 * 600
    v = [int(x, 16) for l in ocd([RDW, 'rdw 0x%x 2' % SYM['flat_stat'], 'rdw 0x%x %d' % (SYM['flat_buf'] + y0 * 100, n), 'rdw 0x%x %d' % (SYM['frame'] + y0 * 100, n), 'rdw 0x%x %d' % (SYM['lcd_stage_a'] + o, m)]).splitlines() if l.startswith('W ') for x in l.split()[1:]]
    g, b, st = struct.pack('<%dI' % n, *v[2:2 + n]), struct.pack('<%dI' % n, *v[2 + n:2 + 2 * n]), struct.pack('<%dI' % m, *v[2 + 2 * n:])
    st = unturn(bytes(o) + st + bytes(60000 - o - 4 * m))[11:]; g = bytes(c ^ 255 for c in g) if v[0] > v[1] else b
    return {(y, x) for y in range(y0, y1 + 1) for x in range(x0, x1 + 1) if not g[(y - y0) * 100 + x] == b[(y - y0) * 100 + x] == st[y * 100 + x]}
def check():
    """the screen is quiet: are the three the same? Reading all takes longer than a caret's blink, so what differs is looked at again alone, which takes some
    milliseconds, up to eight times: a place that never agrees is stale"""
    d = look()
    for t in range(8):
        if not d: checks[0] += 1; checks[2] += t; return
        ys, xs = [p[0] for p in d], [p[1] for p in d]; d &= look(min(ys), max(ys), min(xs), max(xs))
    if d: checks[1] += 1; print('STALE', len(d), 'places, lines %d-%d, bytes %d-%d' % (min(ys), max(ys), min(xs), max(xs)), flush=True)
    else: checks[0] += 1; checks[2] += 8
NM = sorted((int(l.split()[0], 16) & ~1, l.split()[2]) for l in open('pcboot_ram.nm') if len(l.split()) == 3 and l.split()[1] in 'tT' and not l.split()[2].startswith('$'))
VID = re.compile(r'vnbvga_|^[rw](8|16|32)$|^ws$|^phys_(rd|wr)|work_out_pq|^lin_(rd|wr)_slow')
def share():
    """% of the machine's time in the calls for video memory while the pointer goes to and fro (samples of core 1's program counter)"""
    import bisect
    t = ocd(['set i 0', 'while {$i < 130} { incr i; c0 write_memory 0x%x 32 "2 [expr {$i & 1 ? 40 : 4294967256}] [expr {$i & 1 ? 20 : 4294967276}]"; c0 write_memory 0x%x 32 1; for {set j 0} {$j < 40} {incr j} { echo "P [c1 read_memory 0xe000101c 32 1]" } }' % (SYM['input_test'] + 4, SYM['input_test'])])
    p = [int(l.split()[1], 16) for l in t.splitlines() if l.startswith('P ')]; a = [n[0] for n in NM]
    return 100 * sum(bool(VID.search(NM[bisect.bisect_right(a, x) - 1][1])) for x in p) / len(p)
def do(flat, box):
    subprocess.run(['python3', 'pc.py', 'ram', 'go', 'flat=%d' % flat, 'run=0', 'C:\\>|win /3\\n']); time.sleep(17); R = {}
    def act(name, f, wait):
        events(); f(); time.sleep(wait); R.setdefault(name, []).append(last_burst()); check()
    key('f', 'alt'); time.sleep(.5); key('r'); time.sleep(1); typed('winfile'); key('enter'); time.sleep(4)
    for i in range(rounds):
        key('space', 'alt'); time.sleep(.6); act('File Manager to full screen', lambda: key('x'), 1.6)
        key('space', 'alt'); time.sleep(.6); act('and back', lambda: key('r'), 1.6)
    key('f4', 'alt'); time.sleep(1.5)
    key('f', 'alt'); time.sleep(.5); key('r'); time.sleep(1); typed('write readme.wri'); key('enter'); time.sleep(6)
    key('space', 'alt'); time.sleep(.6); key('x'); time.sleep(2.5)
    for i in range(2 * rounds): act('Write, a page down', lambda: key('pgdn'), 1.2)
    key('f4', 'alt'); time.sleep(1.5)
    R['pointer moving: % of time in video calls'] = [share() for i in range(3)]
    for i in range(20): wr(SYM['input_test'] + 4, [2, (i * 77 % 200 - 100) & 0xffffffff, (i * 53 % 160 - 80) & 0xffffffff]); wr(SYM['input_test'], [1]); check()
    print('checks good %d, stale %d (looks needed beyond the first: %d)' % tuple(checks), flush=True)
    if box:			# a DOS box: full screen, window, full, window, closed
        key('f', 'alt'); time.sleep(.5); key('r'); time.sleep(1); typed('command'); key('.'); typed('com'); key('enter'); time.sleep(5)
        subprocess.run(['python3', 'pc.py', 'ram', 'shot', 'box1.pbm'])
        for i in range(4): key('enter', 'alt'); time.sleep(3.5); check(); subprocess.run(['python3', 'pc.py', 'ram', 'shot', 'box%d.pbm' % (i + 2)])
        typed('exit'); key('enter'); time.sleep(3.5); check(); subprocess.run(['python3', 'pc.py', 'ram', 'shot', 'box6.pbm']); stat()
        print('checks good %d, stale %d (looks needed beyond the first: %d)' % tuple(checks), flush=True)
    return R
r = [do(k, k) for k in (0, 1)]
for n in r[0]: print('%-42s off %s   on %s' % (n, *[' '.join('%.0f' % x if x and x > 20 else '%.2f' % (x or 0) for x in q[n]) + ' (mean %.1f)' % (sum(x or 0 for x in q[n]) / len(q[n])) for q in r]))
print('DRAWDONE')
