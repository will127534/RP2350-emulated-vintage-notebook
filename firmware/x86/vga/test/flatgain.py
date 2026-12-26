"""flatgain.py <image> [program, default ./pcbench_plain] : what the flat path saves. The same drawing actions without and with it, the guest at 4 million
instructions a second (the notebook's speed); counted: the Pi's own instructions in the whole program (user mode, perf_event_open)."""
import ctypes, os, shutil, socket, struct, subprocess, sys, time
libc = ctypes.CDLL(None, use_errno=True)
def counter(pid):
    a = struct.pack('<IIQQQQQ', 0, 112, 1, 0, 0, 0, 0x60).ljust(112, b'\0')     # hardware, instructions, not kernel, not hypervisor
    fd = libc.syscall(241, a, pid, -1, -1, 0)
    if fd < 0: sys.exit('perf_event_open: ' + os.strerror(ctypes.get_errno()))
    return lambda: struct.unpack('<Q', os.read(fd, 8))[0]
def session(flat, draw, port):
    img = 'gain%d.img' % flat; shutil.copy(sys.argv[1], img)
    p = subprocess.Popen([sys.argv[2] if len(sys.argv) > 2 else './pcbench_plain', '-p', str(port), '-m', '8', '-mips', '4', '-vga', '../../vgabios.bin', '-hda', img, '-c'], env=dict(os.environ, VNB_FLAT=str(flat), VNB_DRAW=str(draw)), stderr=subprocess.DEVNULL)
    time.sleep(0.5); s = socket.create_connection(('127.0.0.1', port)); f = s.makefile('r'); n = counter(p.pid); res = []
    def c(*a):
        for x in a: s.sendall((x + '\n').encode()); r = f.readline().strip()
        return r
    ins = lambda: int(c('stat').split('instructions ')[1].split()[0])
    def alt(k): c('down 38', 'key ' + k, 'up 38')
    def phase(name, *a):
        i, h = ins(), n(); [x() if callable(x) else c(x) for x in a]; res.append((name, ins() - i, n() - h))
    def run(p, ms): alt('21'); c('wait 300', 'key 13', 'wait 800', 'type ' + p + '\\n', 'wait %d' % ms)
    c('until 60 C:\\>', 'type win /3\\n'); phase('win /3 start', 'wait 11000')
    phase('nothing, 2 s', 'wait 2000')
    phase('menu open and closed, 4 times', *[lambda: alt('21'), 'wait 150', 'key 01', 'key 01', 'wait 150'] * 4)
    run('winfile', 3500); phase('File Manager to full screen and back, 3 times', *[lambda: alt('39'), 'type x', 'wait 500', lambda: alt('39'), 'type r', 'wait 500'] * 3)
    alt('3e'); c('wait 1200'); run('write readme.wri', 6000); alt('39'); c('type x', 'wait 2500')
    phase('Write, 10 pages down', *['key e051', 'wait 300'] * 10)
    phase('Write, 20 lines down', *['key e050', 'wait 40'] * 40)
    phase('pointer, 60 steps', *['mouse 3 2 0'] * 60)
    c('quit'); p.wait(); os.remove(img); return res
print('%-46s %10s %10s %10s %7s' % ('', 'guest, M', 'off, M', 'on, M', 'less'))
for draw in (0, 1):
    r = [session(k, draw, 7160 + k) for k in (0, 1)]
    print('with 60 pictures a second:' if draw else 'the machine alone, nothing drawn (on the board core 0 draws):')
    for a, b in zip(*r): print('%-46s %10.2f %10.1f %10.1f %6.1f%%' % (a[0], a[1] / 1e6, a[2] / 1e6, b[2] / 1e6, 100 * (1 - b[2] / a[2])), '' if a[1] == b[1] else 'GUEST DIFFERS')
