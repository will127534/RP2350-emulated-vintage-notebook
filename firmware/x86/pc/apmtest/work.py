"""work.py <on|off> <port>: programs that ask for a key while they work must not be slowed: a QBasic loop with INKEY$ in it, TYPE and DIR with DOS' own Ctrl-C look"""
import lib, sys, re
w, port = sys.argv[1], int(sys.argv[2]); d = lib.IMG + '/plain.img'
sys.path.insert(0, lib.HERE + '/../../ref'); import fat16, shutil
shutil.copy(d, lib.IMG + '/work%s.img' % w); I = fat16.Fat(lib.IMG + '/work%s.img' % w)
B = ['T = TIMER: X = 0', 'FOR I = 1 TO 6000: A$ = INKEY$: X = X + SQR(I): NEXT', 'PRINT "SUM"; X; TIMER - T',
     'T = TIMER', 'FOR I = 1 TO 6000: A$ = INKEY$: NEXT', 'PRINT "EMPTY"; TIMER - T', 'T = TIMER: L& = 0', 'DO: L& = L& + 1: LOOP UNTIL L& = 9000 OR INKEY$ <> ""', 'PRINT "LONG"; TIMER - T', 'SYSTEM']
I.put('TEMP', 'W.BAS', '\r\n'.join(B).encode() + b'\r\n'); I.flush(); I.f.close()
p = lib.pc(w, 'work' + w, 'work' + w, port=port); p.until(60, 'C:\\>'); p.go(1); w == 'on' and p.do('apm')
a = lib.stat(p); x = p.cmd('qbasic /run c:\\temp\\w.bas', 40); print(w, ' '.join(re.findall(r'(?:SUM|EMPTY|LONG)[^\n]*', x)))
if w == 'on': print(p.do('apm').split('protected')[0])
a = lib.stat(p); p.go("'dir c:\\windows\\system /s", 'enter'); p.until(30, 'bytes free'); print(w, 'dir /s %.2f s' % (lib.stat(p)['t'] - a['t'])); p.off()
