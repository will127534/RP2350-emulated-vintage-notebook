"""dial.py <on|off> <image> <port> [command before]: LSPPP dials; what the PC does if it stands still"""
import lib, sys
w, im, port = sys.argv[1], sys.argv[2], int(sys.argv[3]); pre = sys.argv[4:]
p = lib.pc(w, im, 'dial%d' % port, port=port, modem=port + 100); p.until(60, 'C:\\>'); p.go(1)
for c in pre: print(p.cmd(c)[-600:])
p.go("'online", 'enter')
r = p.until(12, 'type OFFLINE'); print(w, im, pre, r[:40])
if not r.startswith('ok'):
    import re
    for i in range(8): r = p.do('regs'); print(r)
    cs, ip = re.search(r'cs:ip (\w+):(\w+)', r).groups(); a = int(cs, 16) * 16 + int(ip, 16); print(hex(a), p.do('peek %x 48' % (a - 16)))
    ss, sp = re.search(r'sp (\w+)', r)[1], re.search(r'ss (\w+)', r)[1]; print('stack', p.do('peek %x 96' % (int(sp, 16) * 16 + int(ss, 16))))
    print(p.do('com')[:300]); print(p.cmd('mem /d')[:100]) if 0 else None
p.off()
