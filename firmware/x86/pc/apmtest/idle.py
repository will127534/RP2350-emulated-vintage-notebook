"""idle.py <image> <port> [mips]: rest while DOS programs wait for a key, and that work is not slowed: a loop with a key question in it, DIR of the disk"""
import lib, sys
p = lib.pc('on', sys.argv[1], 'idle', port=int(sys.argv[2]), mips=float((sys.argv[3:] or [4])[0])); p.until(60, 'C:\\>'); p.go(1)
def look(what): p.go(3); p.do('apm'); p.go(5); print('%-10s' % what, p.do('apm').split('since the last')[1][5:].split('; calls')[0], flush=True)
look('prompt')
for c, k in (('edit', ['esc', 'alt-f', "'x"]), ('qbasic', ['esc', 'alt-f', "'x"]), ('choice', ["'y"]), ('more < con', ['ctrl-c']), ('msd', ['f3']), ('pause', ['sp']), ('debug', ["'q", 'enter'])):
    p.go("'" + c, 'enter', 2.5); look(c); p.go(*k); p.go(1)
p.off()
