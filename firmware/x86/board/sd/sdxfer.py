"""sdxfer.py (beside pc.py): the whole of PC/WIN31.HDD on the notebook's SD card to and from a file, through the debug probe. pc.py ram sdget | sdput.
The firmware does the card's part (pcdisk.c, pcdisk_xfer_step). Blocks of 8 KB; a sum of each tells what has to travel; empty blocks never do."""
import os, struct, subprocess, sys, tempfile, time, zlib
B = 8192
ENTER, SUMS, READ, BEGIN, WRITE, FINISH, LEAVE = range(1, 8)
WHY = {1: 'the card or PC/WIN31.HDD cannot be opened, or is not the one the PC started with', 2: 'the file is longer than 128 MB', 3: 'the card gave a read error', 4: 'the card did not take the data',
       5: 'wrong order', 6: 'beyond the end of the disk', 7: 'block 0 was not sent', 8: 'the PC cannot go on', 98: 'no card', 99: 'the PC was not parked: firmware restarted?'}
F = 'go n result done parked sums list data room sectors dirty on'.split()
class Fail(Exception): pass
class Stopped(Fail): pass		# the probe's own link, not the firmware or the card
def ocd(tcl, x, show=None):
    """one OpenOCD for a whole stage; x: address of pcdisk_xfer"""
    if subprocess.run(['pgrep', '-x', 'openocd'], capture_output=True).stdout: raise Fail('an OpenOCD is running: not touching the board')
    env = dict(os.environ)
    for l in (open(os.path.expanduser('~/opt/env.sh')) if os.path.exists(os.path.expanduser('~/opt/env.sh')) else ()):
        k, v = l.strip()[7:].split('=', 1); env[k] = os.path.expandvars(v)
    pre = '''proc rd {a} { return [expr {[lindex [c0 read_memory $a 32 1] 0] + 0}] }
proc cmd {c n} { while {[rd %d]} { sleep 50 }; c0 write_memory %d 32 $n; c0 write_memory %d 32 $c
 set t [clock seconds]; set s 0
 while {[rd %d]} { sleep 10; if {[clock seconds] - $s >= 5} { set s [clock seconds]; echo "AT [rd %d]" }; if {[clock seconds] - $t > 180} { echo "RESULT -1"; shutdown error; return -code error stop } }
 set r [rd %d]; if {$r != 0} { echo "RESULT $r"; shutdown error; return -code error stop } }
''' % (x, x + 4, x, x, x + 12, x + 8)
    with tempfile.NamedTemporaryFile('w', suffix='.tcl', delete=False) as f: f.write(pre + tcl + '\necho STAGE_DONE\nshutdown\n')
    p = subprocess.Popen(['timeout', '660', 'openocd', '-f', os.path.dirname(os.path.abspath(__file__)) + '/../ap.cfg', '-c', 'adapter speed 8000', '-f', f.name], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
    out, bad = [], None
    for l in p.stdout:
        out.append(l)
        if l.startswith('RESULT'): bad = int(l.split()[1])
        elif show and l.startswith('AT '): show(int(l.split()[1]))
        elif show and l.startswith('BATCH '): show(l)
    p.wait(); os.unlink(f.name)
    if bad is not None: raise Fail('the firmware says: %s' % ('no answer' if bad == -1 else WHY.get(bad, bad)))
    if 'STAGE_DONE\n' not in out: raise Stopped('the probe stopped:\n' + ''.join(out[-4:]))
def main(SYM, rd1, a):
    if len(a) < 2 or 'pcdisk_xfer' not in SYM: sys.exit('sdget <file> | sdput <file> [yes [stay]]; the firmware must have the SD card part')
    def rd(at, n):
        try: return rd1(at, n)
        except SystemExit as e: raise Stopped(str(e))
    have = {}		# sdget: block -> bytes, kept when the link breaks
    for k in range(6):
        try: return (get if a[0] == 'sdget' else put)(SYM['pcdisk_xfer'], rd, a[1], 'yes' in a[2:], 'stay' in a[2:], have)
        except Stopped as e: print(e, 'link to the probe lost, going on (%d)' % (k + 1), flush=True); time.sleep(2)
        except Fail as e: sys.exit('NOT DONE: %s' % e)
    sys.exit('NOT DONE: the link to the probe broke six times. Run it again')
def show(l):
    if isinstance(l, int): return
    i, n, kb = map(int, l.split()[1:4]); print('  %3d %% (%.1f MB)' % (100 * i // n, kb / 1024), flush=True)
def sums(x, rd, t, enter):
    n = 0; o = t + '/sums'
    ocd(('cmd %d 0\n' % ENTER if enter else '') + 'cmd %d 0\ndump_image %s [rd %d] [expr {([rd %d] + 15) / 16 * 4}]' % (SUMS, o, x + 20, x + 36), x)
    d = open(o, 'rb').read(); return struct.unpack('<%dI' % (len(d) // 4), d), dict(zip(F, rd(x, 12)))
def leave(x, s):
    if s['on'] and not s['dirty']: ocd('cmd %d 0' % LEAVE, x); print('the PC goes on')
    else: reset()
def reset():
    subprocess.run([os.path.dirname(os.path.abspath(__file__)) + '/../reset.sh']); print('chip reset: the PC starts again')
def get(x, rd, name, _, stay, have):
    t0 = time.time()
    with tempfile.TemporaryDirectory() as t:
        c, s = sums(x, rd, t, True); size = s['sectors'] * 512; t1 = time.time()
        ln = lambda i: min(B, size - i * B)
        zero = {k: zlib.crc32(bytes(k)) for k in {B, ln(len(c) - 1)}}; full = [i for i in range(len(c)) if c[i] != zero[ln(i)]]
        want = [i for i in full if i not in have or zlib.crc32(have[i]) != c[i]]
        print('%d sectors, %d of %d blocks not empty; sums took %.0f s' % (s['sectors'], len(full), len(c), t1 - t0), flush=True)
        r = s['room']; tcl = ''
        for k in range(0, len(want), r):
            w = want[k:k + r]; open('%s/l%d' % (t, k), 'wb').write(struct.pack('<%dI' % len(w), *w))
            tcl += 'load_image %s/l%d [rd %d] bin\ncmd %d %d\ndump_image %s/d%d [rd %d] %d\necho "BATCH %d %d %d"\n' % (t, k, x + 24, READ, len(w), t, k, x + 28, len(w) * B, k + len(w), len(want), (k + len(w)) * 8)
        try: want and ocd(tcl, x, show)
        finally:
            for k in range(0, len(want), r):
                w = want[k:k + r]; p = '%s/d%d' % (t, k)
                if os.path.exists(p) and os.path.getsize(p) == len(w) * B:
                    d = open(p, 'rb').read(); have.update({i: d[j * B:j * B + ln(i)] for j, i in enumerate(w)})
        wrong = sum(zlib.crc32(have[i]) != c[i] for i in full)
        with open(name + '.part', 'wb') as f:
            f.truncate(size)
            for i in full: f.seek(i * B); f.write(have[i])
        t2 = time.time(); stay or leave(x, s)
        if wrong: raise Fail('%d blocks came over wrong; %s.part is not to be trusted' % (wrong, name))
        os.replace(name + '.part', name)
        print('DONE: %s, %d bytes, every block with the right sum; %.0f s in all, %.0f KB/s' % (name, size, t2 - t0, len(want) * 8 / max(t2 - t1, .1)))
        with open(name, 'rb') as f:
            if f.read(7) == b'VNB386:': print('BUT: this disk is half written, its last sdput was cut off')
def put(x, rd, name, yes, stay, _):
    t0 = time.time(); img = open(name, 'rb').read()
    if len(img) % 512 or img[510:512] != b'\x55\xaa': raise Fail('%s is not a hard-disk image' % name)
    with tempfile.TemporaryDirectory() as t:
        c, s = sums(x, rd, t, True); size = s['sectors'] * 512
        if len(img) > size: leave(x, s); raise Fail('the image has %d bytes, the file on the card %d: it cannot grow' % (len(img), size))
        img += bytes(size - len(img)); blk = [img[i * B:i * B + B] for i in range(len(c))]; mine = [zlib.crc32(b) for b in blk]
        diff = [i for i in range(len(c)) if mine[i] != c[i]]; t1 = time.time()
        print('%d of %d blocks differ, %d of them empty; sums took %.0f s' % (len(diff), len(c), sum(not any(blk[i]) for i in diff), t1 - t0), flush=True)
        if not diff: leave(x, s); print('DONE: the card has this disk already'); return
        if not yes: leave(x, s); print('NOTHING WRITTEN. Save the present disk with sdget <file> first, then: sdput %s yes' % name); return
        if 0 not in diff: diff = [0] + diff
        r = s['room']; tcl = 'cmd %d 0\n' % BEGIN; kb = 0
        for k in range(0, len(diff), r):		# the data of a batch without gaps; runs of empty blocks at both ends are not loaded
            w = diff[k:k + r]; e = [not any(blk[i]) for i in w]
            open('%s/l%d' % (t, k), 'wb').write(struct.pack('<%dI' % len(w), *(i | (z << 31) for i, z in zip(w, e))))
            tcl += 'load_image %s/l%d [rd %d] bin\n' % (t, k, x + 24); j = 0
            while j < len(w):
                m = j
                while m < len(w) and not e[m]: m += 1
                if m > j:
                    open('%s/d%d' % (t, k + j), 'wb').write(b''.join(blk[i].ljust(B, b'\0') for i in w[j:m])); kb += (m - j) * 8
                    tcl += 'load_image %s/d%d [expr {[rd %d] + %d}] bin\n' % (t, k + j, x + 28, j * B)
                j = m + 1
            tcl += 'cmd %d %d\necho "BATCH %d %d %d"\n' % (WRITE, len(w), k + len(w), len(diff), kb)
        ocd(tcl + 'cmd %d 0' % FINISH, x, show); t2 = time.time()
        print('written in %.0f s, %.1f MB sent, %.0f KB/s; reading all of the card\'s file again' % (t2 - t1, kb / 1024, kb / (t2 - t1)), flush=True)
        c, s = sums(x, rd, t, False); bad = [i for i in range(len(c)) if c[i] != mine[i]]
        if bad: raise Fail('%d blocks on the card are wrong, the first is %d. The PC stays parked: run sdput again' % (len(bad), bad[0]))
        print('DONE: all %d blocks on the card are those of %s; %.0f s in all' % (len(c), name, time.time() - t0))
        if not stay: reset()		# stay: the PC remains parked (to sdget it unchanged)
