"""probe.py: memory of the running RP2350 through a CMSIS-DAP debug probe and ap.cfg beside this file. The cores are never halted; one OpenOCD at a time.
OpenOCD is taken from PATH; a file ~/opt/env.sh with lines `export NAME=value`, if there, is put into its environment first."""
import os, subprocess, sys

def ocd(cmds):
    if subprocess.run(['pgrep', '-x', 'openocd'], capture_output=True).stdout:
        sys.exit('an OpenOCD is running: not touching the board')
    env = dict(os.environ)
    for l in (open(os.path.expanduser('~/opt/env.sh')) if os.path.exists(os.path.expanduser('~/opt/env.sh')) else ()):		# export A=B:$C
        k, v = l.strip()[7:].split('=', 1)
        env[k] = os.path.expandvars(v)
    a = ['timeout', '90', 'openocd', '-f', os.path.dirname(os.path.abspath(__file__)) + '/ap.cfg', '-c', 'adapter speed 8000']
    for c in cmds + ['shutdown']:
        a += ['-c', c]
    r = subprocess.run(a, capture_output=True, text=True, env=env)
    return r.stdout + r.stderr

def rd(addr, words):
    c = ['proc rdw {a n} { while {$n > 0} { set k [expr {$n > 128 ? 128 : $n}]; echo "W [c0 read_memory $a 32 $k]"; incr a [expr {$k * 4}]; incr n [expr {-$k}] } }',
         'rdw 0x%x %d' % (addr, words)]
    t = ocd(c)
    v = [int(x, 16) for l in t.splitlines() if l.startswith('W ') for x in l.split()[1:]]
    if len(v) != words:
        sys.exit('read failed:\n' + t[-1500:])
    return v

def wr(addr, words):
    """write 32-bit words, in pieces, and say whether OpenOCD got through"""
    with open('wr.tcl', 'w') as f:
        for i in range(0, len(words), 256):
            f.write('c0 write_memory 0x%x 32 {%s}\n' % (addr + 4 * i, ' '.join('0x%x' % x for x in words[i:i + 256])))
    t = ocd(['source wr.tcl', 'echo WRITTEN'])
    if 'WRITTEN' not in t: sys.exit(t[-2000:])
