"""polls.py <image> <port> [program, keys to leave it]: instructions and port accesses for each INT 16h while a DOS program waits for a key"""
import lib, re, sys
p = lib.pc('off', sys.argv[1], 'polls', port=int(sys.argv[2])); p.until(60, 'C:\\>'); p.go(1)
def look(what):
    g = lambda: [int(re.search(k + r'(\d+)', p.do('stat'))[1]) for k in ('instructions ', r' 16:', 'port in ', ' out ', 'bios calls ')]
    a = g(); p.go(2); b = g(); d = [y - x for x, y in zip(a, b)]
    print('%-10s %6d INT 16h, %.0f instructions each; ports in %d, out %d without BIOS calls' % (what, d[1], d[0] / max(1, d[1]), d[2], d[3] - d[4]), flush=True)
look('prompt')
for c, k in (('edit', ['esc', 'alt-f', "'x"]), ('qbasic', ['esc', 'alt-f', "'x"]), ('choice', ["'y"]), ('more < con', ['ctrl-c']), ('msd', ['f3']), ('pause', ['sp']), ('debug', ["'q", 'enter'])):
    p.go("'" + c, 'enter', 2.5); look(c); p.go(*k); p.go(1)
p.off()
