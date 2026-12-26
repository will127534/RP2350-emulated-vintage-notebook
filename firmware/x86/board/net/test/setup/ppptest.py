#!/usr/bin/env python3
"""ppptest.py <folder> <image with install.py's work>: enhanced mode, two DOS boxes. One dials with LSPPP (ONLINE) and fetches a file of random bytes with HTGET through PPP on COM1;
in the other, meanwhile, NOTEBOOK searches networks and mice, joins and pairs. The file on the disk is then compared with the original. NOSETUP=1: the same without NOTEBOOK.
CONTROL=1: a second DOS box that only lists a folder, to tell what Windows itself does to the transfer."""
import os, random, shutil, subprocess, sys, time
import session as S, fat16
sys.path.insert(0, S.X + '/setupapp')
out, src = S.OUT, sys.argv[2]; P = S.PORT; img = out + '/p.img'; os.makedirs(out + '/www', exist_ok=True)
want = random.Random(5).randbytes(int(os.environ.get('BYTES', 400000))); open(out + '/www/r.bin', 'wb').write(want)
shutil.copy(src, img); os.chmod(img, 0o644); F = fat16.Fat(img)
p = bytearray(F.get('WINDOWS/NOTEBOOK.PIF')); p[0x24:0x24 + 63] = b'C:\\COMMAND.COM'.ljust(63, b'\0'); p[2:32] = b'BOX'.ljust(30); p[0x1b9:0x1bb] = p[0x20:0x22] = b'\x80\2'; F.put('WINDOWS', 'BOX.PIF', bytes(p))
F.put('', 'GET.BAT', b'CALL ONLINE\r\nHTGET -o C:\\R.BIN http://10.0.5.9:%d/r.bin\r\nECHO FETCHED\r\n' % (P + 5)); F.flush(); F.f.close()
web = subprocess.Popen([sys.executable, '-m', 'http.server', str(P + 5), '-b', '127.0.0.1', '-d', out + '/www'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
mod = subprocess.Popen([sys.executable, S.X + '/pc/comtest/pppmodem.py', str(P + 4), out + '/modem.log'], stdout=subprocess.PIPE); mod.stdout.readline()
e = S.Esp(P + 4); pc = S.start(img); g = pc.go
pc.until(60, 'Windows 3.1'); g("'3", 'enter'); pc.until(60, 'C:\\>'); g("'win /3", 'enter', 9, 'alt-f', "'r", 1, "'box.pif", 'enter', 4, "'\\get", 'enter', 9, '=p1_online')
t0 = time.time()
if os.environ.get('CONTROL'):
    S.drive.SC['tab'] = 0x0f; g('alt-tab', 1, 'alt-f', "'r", 1, "'box.pif", 'enter', 3)
    for i in range(8): g("'dir \\windows", 'enter', 3)
elif not os.environ.get('NOSETUP'):
    S.drive.SC['tab'] = 0x0f; g('alt-tab', 1, 'alt-f', "'r", 1, "'notebook.pif", 'enter', 3); e('nets 20'); e('mice 3')
    g("'w", 5, '=p2_networks', 'down', 'down', 'enter', 1, "'" + S.PW, 'enter', 4, '=p3_joined', 'sp', "'p", 8, 'down', 'enter', 5, '=p4_paired', 'sp', 1)
while time.time() - t0 < 200 and 'down %d' % len(want) not in open(out + '/modem.log').read() and not any('done' in l and 'down 4' in l for l in open(out + '/modem.log')): time.sleep(1); g(.5)
g(6, '=p5_end'); print(e('show')); pc.off(); e.p.kill(); mod.kill(); web.kill()
F = fat16.Fat(img)
try: got = F.get('R.BIN')
except AssertionError: got = b''
print(open(out + '/modem.log').read()[-700:]); print('bytes', len(got), 'of', len(want), 'EQUAL' if got == want else 'DIFFERENT')
