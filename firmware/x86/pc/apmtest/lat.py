"""lat.py <on|off> <image> <port>: from a key or a mouse movement to the first change of the picture, 40 of each, at changing moments; machine of 4 M instructions/s"""
import lib, sys
w, im, port = sys.argv[1:4]; tag = '%s %-5s' % (w, im)
def go(what, cmds, rest=620):
    v = []
    for i, c in enumerate(cmds):
        p.do('wait %d' % (rest + 37 * i % 211)); v.append(int(p.do(c).split()[1]) / 1e3); p.do('wait 60')
    v.sort(); print('%s %-22s median %6.2f ms, 9 of 10 below %6.2f, longest %6.2f' % (tag, what, v[len(v) // 2], v[len(v) * 9 // 10], v[-1]), flush=True)
KEYS = ['lat k %x' % k for k in (0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23) * 5]
p = lib.pc(w, im, 'la_%s_%s' % (w, im), port=int(port)); p.until(60, 'C:\\>'); p.go(1); go('letter, DOS prompt', KEYS); go('after 4 s of rest', KEYS[:16], 4000); p.go('esc')
for m in '3s':
    p.go("'win /" + m, 'enter', 9)
    go('mouse, desktop /' + m, ['lat m %d %d' % ((3, 2) if i % 2 else (-3, -2)) for i in range(40)])
    p.go('alt-f', "'r", .5, "'notepad", 'enter', 4); go('letter, Notepad /' + m, KEYS)
    if m == '3': p.pic('np')
    p.go('alt-f', "'x", 1, "'n", 2, 'alt-f', "'x", 1, 'enter', 4); print(p.until(20, 'C:\\>')[:20])
if w == 'on': print(p.do('apm'))
p.off()
