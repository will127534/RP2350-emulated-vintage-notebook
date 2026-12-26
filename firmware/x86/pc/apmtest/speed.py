"""speed.py <on|off> <plain|win|power> <3|s> <port>: the idle DOS prompt, the start of Windows, the idle desktop, on a machine of 4 million instructions a second"""
import lib, sys
w, im, m, port = sys.argv[1:5]; tag = '%s %-5s /%s' % (w, im, m)
p = lib.pc(w, im, 'sp_%s_%s_%s' % (w, im, m), port=int(port)); p.until(60, 'C:\\>'); p.go(1)
if w == 'on': p.do('apm')
r = lib.rate(p, 10); a = p.do('apm') if w == 'on' else ''
print(tag, 'prompt idle %.3f M/s' % r, a.split('since the last look')[-1], flush=True)
if im == 'power': print(p.cmd('mem /c /p').replace('\n\n', '\n')[-900:])
s, n = lib.desktop(p, '/' + m); print(tag, 'start %.2f s, %.2f M instructions' % (s, n))
p.go(5); w == 'on' and p.do('apm'); r = lib.rate(p, 10); a = p.do('apm') if w == 'on' else ''
print(tag, 'desktop idle %.3f M/s' % r, a.split('since the last look')[-1]); p.pic('desk'); p.off()
