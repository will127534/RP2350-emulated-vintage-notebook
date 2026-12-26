#!/usr/bin/env python3
"""run.py: the test firmware (x86bench) through the debug probe. Only memory reads and writes through ap.cfg: the cores are never halted.
  run.py stat                 what the firmware is doing
  run.py res [first [last]]   table of results
  run.py seg <n>              result n by 10-million-instruction segments
  run.py load <module.bin>    a RAM module (build.py mod ... ram) into MOD_TEXT; the firmware must be idle
  run.py job <key=value> ...  add a job: mod= rec= from= to= m1= state= flags= ev2= ev3= stride= kind= (mod=ram: the loaded module)
  run.py wait [seconds]       until idle (at most 90 s by default)
  run.py clear                empty the job list (idle only; results are overwritten by the next jobs)
  run.py peek <address> <words>
Addresses come from x86bench.nm (nm of the flashed ELF) in this folder."""
import os, struct, sys, time
os.chdir(os.path.dirname(os.path.abspath(__file__)))
from probe import ocd, rd, wr
SYM = {l.split()[2]: int(l.split()[0], 16) for l in open('x86bench.nm') if len(l.split()) == 3}
ST, JOBS, RES = SYM['status'], SYM['jobs'], SYM['results']
JOBLEN, RESLEN = 48, 488
MOD_TEXT = 0x20012000
KEYS = 'kind mod rec from to m1 state flags ev2 ev3 stride pad'.split()

def stat(show=True):
    v = rd(ST, 20)
    n = 'magic njobs done progress slice heartbeat phase sys_hz vreg psram m0 m1'.split()
    d = dict(zip(n, v)); d['fault'] = v[12:20]
    if d['magic'] != 0x33383642:
        sys.exit('test firmware not running? magic %08x' % d['magic'])
    if show:
        print('jobs %(done)d / %(njobs)d done, phase %(phase)x (0 idle, 1 load, 2 memory, 3 warm-up, 4 measure, 5 check), checkpoint %(progress)d slice %(slice)d beat %(heartbeat)d' % d)
        print('clk_sys %(sys_hz)d vreg code %(vreg)d psram %(psram)d m0.timing %(m0)08x m1.timing %(m1)08x' % d, 'FAULT ' + ' '.join('%08x' % x for x in d['fault']) if any(d['fault']) else '')
    return d

def result(i):
    b = struct.pack('<%dI' % (RESLEN // 4), *rd(RES + i * RESLEN, RESLEN // 4))
    r = dict(zip(KEYS, struct.unpack_from('<12I', b, 0)))
    r['status'], r['insn'], r['us'], r['m1t'] = struct.unpack_from('<4I', b, 48)
    r['cyc'], r['b0'], r['b1'], r['b2'], r['b3'], r['hit'], r['acc'] = struct.unpack_from('<7Q', b, 64)
    r['slices'], r['badcp'], r['hash'], r['want'] = struct.unpack_from('<4I', b, 120)
    r['seg'] = struct.unpack_from('<32I', b, 136); r['stall'] = struct.unpack_from('<32I', b, 264)
    r['stats'] = struct.unpack_from('<8I', b, 392)
    r['name'] = b[424:488].split(b'\0')[0].decode('latin1')
    return r

def show(i, r):
    n = r['insn'] or 1
    what = ('std ' if r['rec'] == 0 else 'enh ') + '%d-%d' % (r['from'], r['to']) if r['kind'] == 0 else 'synth +%x %s' % (r['stride'], 'RAM' if r['flags'] & 2 else 'PSRAM')
    ok = {0: 'not run', 1: 'running', 2: 'ok'}.get(r['status'], 'BAD %08x cp %d %08x/%08x' % (r['status'], r['badcp'], r['hash'], r['want']))
    print('%2d %-18s %-46s %s %6.1fM ins %7.1f s wall | %6.2f M/s  %6.1f cyc/ins  xip stall %5.1f  acc %5.2f miss %5.3f/ins  c2 %6.3f c3 %6.3f%s%s%s' % (
        i, what, r['name'], ok, n / 1e6, r['us'] / 1e6, n / (r['cyc'] / 300e6) / 1e6 if r['cyc'] else 0, r['cyc'] / n, (r['b0'] + r['b1']) / n,
        r['acc'] / n, (r['acc'] - r['hit']) / n, r['b2'] / n, r['b3'] / n, ' m1=%08x' % r['m1t'], ' state=%08x' % r['state'] if r['state'] else '',
        ' stats ' + ' '.join('%d' % x for x in r['stats']) if any(r['stats']) else (' hash %08x' % r['hash'] if r['kind'] else '')))

a = sys.argv[1:]
if a[0] == 'stat': stat()
elif a[0] == 'res':
    d = stat(); lo = int(a[1]) if len(a) > 1 else 0; hi = int(a[2]) if len(a) > 2 else (d['done'] - 1 if len(a) < 2 else lo)
    for i in range(lo, hi + 1): show(i, result(i))
elif a[0] == 'seg':
    r = result(int(a[1])); show(int(a[1]), r)
    for k in range(r['from'], r['to']):
        print('%3d-%3dM  %6.1f cyc/ins  %5.2f M/s  stall %5.1f' % (k * 10, k * 10 + 10, r['seg'][k] / 1e4, 3000 / (r['seg'][k] / 1e3) if r['seg'][k] else 0, r['stall'][k] / 1e4))
elif a[0] == 'load':
    if stat()['phase']: sys.exit('not idle')
    d = open(a[1], 'rb').read(); d += bytes(-len(d) % 4)
    w = struct.unpack('<%dI' % (len(d) // 4), d)
    wr(MOD_TEXT, w)
    b = struct.pack('<%dI' % len(w), *rd(MOD_TEXT, len(w)))
    print('loaded', len(d), 'bytes,', 'read back right' if b == d else 'READ BACK WRONG')
elif a[0] == 'job':
    d = stat(False); j = dict.fromkeys(KEYS, 0)
    for x in a[1:]:
        k, v = x.split('='); j[k] = 0xffffffff if v == 'ram' else int(v, 0)
    n = d['njobs']
    if n >= 48: sys.exit('job list full')
    ocd(['c0 write_memory 0x%x 32 {%s}' % (JOBS + n * JOBLEN, ' '.join('0x%x' % j[k] for k in KEYS)), 'c0 write_memory 0x%x 32 0x%x' % (ST + 4, n + 1)])
    print('job', n)
elif a[0] == 'wait':
    t = time.time(); lim = float(a[1]) if len(a) > 1 else 90
    while True:
        d = stat(False)
        if d['done'] == d['njobs'] and d['phase'] == 0: print('idle,', d['done'], 'jobs done'); break
        if any(d['fault']) or time.time() - t > lim: stat(); break
        time.sleep(3)
elif a[0] == 'peek': print(' '.join('%08x' % x for x in rd(int(a[1], 0), int(a[2]))))
elif a[0] == 'prof':	# run.py prof <seconds> <file> : program counter of core 0 (DWT_PCSR, nothing is stopped), one hex address a line
    t = ocd(['set f [open %s w]; set e [expr {[clock seconds] + %s}]; while {[clock seconds] < $e} { for {set i 0} {$i < 200} {incr i} { puts $f [c0 read_memory 0xe000101c 32 1] } }; close $f; echo PROFILED' % (a[2], a[1])])
    print('PROFILED' in t, sum(1 for l in open(a[2])), 'samples')
elif a[0] == 'clear':
    if stat(False)['phase']: sys.exit('not idle')
    ocd(['c0 write_memory 0x%x 32 0' % (ST + 4), 'c0 write_memory 0x%x 32 0' % (ST + 8)])
