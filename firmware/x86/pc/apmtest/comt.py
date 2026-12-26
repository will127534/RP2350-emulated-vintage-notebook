"""comt.py <on|off> <image> <port>: COMT.COM (16,384 random bytes from the fake modem ../comtest/modem.py and each sent back) in a DOS box of Windows /3, 9600, 19200"""
import lib, sys, subprocess, time, re, shutil
w, im, port = sys.argv[1], sys.argv[2], int(sys.argv[3]); C = lib.HERE + '/../comtest'; o = 'comt_' + w
sys.path.insert(0, lib.HERE + '/../../ref'); import fat16
subprocess.run([sys.executable, C + '/mkcom.py', 'COMT.COM'], cwd=lib.HERE, check=True)
import os
shutil.copy(lib.IMG + '/%s.img' % im, lib.IMG + '/comt.img'); I = fat16.Fat(lib.IMG + '/comt.img')
I.put('TEMP', 'COMT.COM', open(lib.HERE + '/COMT.COM', 'rb').read()); I.flush(); I.f.close()
for d in 'c', '6':
    os.makedirs(o, exist_ok=True); m = subprocess.Popen([sys.executable, C + '/modem.py', str(port + 1), o + '/modem.log'], stdout=subprocess.DEVNULL); time.sleep(1)
    p = lib.pc(w, 'comt', o, '-com', port + 1, port=port); p.until(60, 'C:\\>'); p.go(1, "'win /3", 'enter', 9, 'alt-f', "'r", .5, "'command.com", 'enter', 5)
    a = lib.stat(p); p.go("'c:\\temp\\comt " + d, 'enter'); r = p.until(70, '4000 '); b = lib.stat(p); p.go(.5)
    print(w, 'divisor', d, re.findall('4000 [0-9A-F]* [0-9A-F]* [0-9A-F]*', p.text())[-1:], '%.2f s' % (b['t'] - a['t']), p.do('com')[:60], '; modem:', [l.strip() for l in open(o + '/modem.log') if 'GO:' in l][-1:], flush=True)
    p.off(); m.terminate(); m.wait()
