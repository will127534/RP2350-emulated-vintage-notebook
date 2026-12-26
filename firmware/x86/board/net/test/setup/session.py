#!/usr/bin/env python3
"""session.py <folder> [image] (after build.sh; NOTEBOOK.EXE, built from ../../../../setupapp/NOTEBOOK.C, in EXE) : NOTEBOOK.EXE at the DOS prompt against fakeesp.py, every screen as a picture in <folder>.
What is expected on the screen is checked; the last line counts. The password is made up and known to fakeesp.py only."""
import os, shutil, socket, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__)); X = HERE + '/../../../..'; sys.path[:0] = [X + '/ref', X + '/msdos']
import fat16, drive
OUT = os.path.abspath(sys.argv[1]); os.makedirs(OUT, exist_ok=True); IMG = sys.argv[2] if len(sys.argv) > 2 else os.path.expanduser('~/vnb/x86/bench/c_bench.img')
EXE = os.environ.get('EXE', os.path.expanduser('~/vnb/x86/setup/out/NOTEBOOK.EXE')); PORT = int(os.environ.get('PORT', 7351)); PW = 'made-up-pass-1'
good = bad = 0
class Esp:
    def __init__(s, modem=0):
        s.p = subprocess.Popen([sys.executable, '-B', HERE + '/fakeesp.py', str(PORT + 1), OUT + '/esp.log'] + ([str(modem)] if modem else []), stdout=subprocess.PIPE); s.p.stdout.readline()
        time.sleep(.3); s.c = socket.create_connection(('127.0.0.1', PORT + 2)); s.f = s.c.makefile('r')
    def __call__(s, x): s.c.sendall((x + '\n').encode()); return s.f.readline().strip()
def start(img, exe='pcsetup', name='pc', opts=()):
    """our PC with the firmware's link on the stand-in; the clock is the Pi's"""
    p = drive.HERE; link = OUT + '/bin'; os.makedirs(link, exist_ok=True)
    if os.path.lexists(link + '/pcdos'): os.remove(link + '/pcdos')
    os.symlink(HERE + '/' + exe, link + '/pcdos')
    if not os.path.lexists(OUT + '/vgabios.bin'): os.symlink(os.path.expanduser('~/vnb/x86/vgabios.bin'), OUT + '/vgabios.bin')
    drive.HERE = link; pc = drive.PC(hda=img, out=OUT, port=PORT, opts=('-c', '-rt', '-com', PORT + 1, *opts)); drive.HERE = p
    return pc
def disk(img, src=IMG):
    shutil.copy(src, img); os.chmod(img, 0o644); F = fat16.Fat(img); F.put('NET', 'NOTEBOOK.EXE', open(EXE, 'rb').read()); F.flush(); F.f.close()
def see(pc, what, t=20, pic=None, no=None):
    global good, bad
    r = pc.do('until %d %s' % (t, what)); x = pc.text(); ok = r.startswith('ok') and not (no and no in x)
    good += ok; bad += not ok; print('ok  ' if ok else 'BAD ', what, '' if ok else '\n' + x, flush=True)
    if pic: pc.pic(pic)
    return ok
def joins(): return open(OUT + '/esp.log', encoding='utf-8').read().count(' join b')
def same(a, b, what):
    global good, bad
    good += a == b; bad += a != b; print('ok  ' if a == b else 'BAD ', what + ':', a, '' if a == b else 'expected %s' % b, flush=True)
def main():
    e = Esp(); img = OUT + '/s.img'; disk(img); pc = start(img); g = pc.go
    pc.until(60, 'Windows 3.1'); g("'3", 'enter'); pc.until(60, 'C:\\>'); g("'notebook", 'enter')
    see(pc, 'Connected to Kitchen, signal -52 dBm', pic='01_menu'); see(pc, 'Address 192.168.1.77'); see(pc, 'Connected to Old mouse, signal -50 dBm')
    e('nets 0'); g("'w"); see(pc, 'Looking for networks...', pic='02_search'); see(pc, 'No networks found', pic='03_none')
    e('nets 3'); g("'r"); see(pc, 'Linden 14 Guest', pic='04_three'); see(pc, 'Caf? ?bung'); g('esc')
    e('nets 45'); g("'w"); see(pc, 'Thirty-two characters long, yes!', pic='05_forty'); g('end'); see(pc, 'Neighbour 39', pic='06_forty_end'); g('home', 'esc')
    e('nets 20'); g("'w"); see(pc, 'Neighbour 04'); g('down', 'down', 'enter'); see(pc, 'Password for Caf? ?bung', pic='07_password_empty')
    g("'wrong-one-9"); g(1); see(pc, 'keys show as dots', no='wrong-one', pic='08_password_dots'); g('enter'); see(pc, 'Joining Caf? ?bung', pic='09_joining'); see(pc, 'Enter = type it again', pic='10_wrong', no='wrong-one')
    g('enter', "'" + PW + 'x', 'bs', 'enter'); see(pc, 'The notebook joins this network by itself', pic='11_joined'); g('sp'); see(pc, 'Connected to Caf? ?bung, signal'); print(e('show'))
    g("'w"); see(pc, 'connected', 20); g(3.5, 'down', 'enter'); see(pc, 'Join Linden 14 Guest?', no='Joining', pic='12a_open_question'); n = joins(); was = e('show')
    g(2, 'esc'); see(pc, 'What do you want'); g(3); same(joins(), n, 'join frames at the ESP32 after Esc'); same(e('show'), was, 'the stored network after Esc'); see(pc, 'Connected to Caf? ?bung')
    g("'w", 3.5, 'down', 'enter'); see(pc, 'Join Linden 14 Guest?'); g('enter'); see(pc, 'Connected to Linden 14 Guest', pic='12_open_network'); same(joins(), n + 1, 'join frames after Enter'); g('sp')
    g("'w", 3.5, 'enter'); see(pc, 'Password for Kitchen'); g("'abc", 'esc'); see(pc, 'What do you want', no='abc')
    e('nets 3'); g("'w", 3.5); see(pc, 'Kitchen'); e('nets 0'); g('enter', "'" + PW, 'enter'); see(pc, 'That network was not found', 25, pic='13_not_found'); g('sp')
    e('nets 3'); e('slow 1'); g("'w", 3.5, 'down', 'enter', 'enter'); see(pc, 'no connection in 15 seconds', 25, pic='14_failed'); g('sp'); e('slow 0')
    e('joined 1'); e('late 900'); see(pc, 'Connected to Kitchen')		# answers to older questions come late: none may be taken for the join's
    for k in range(3): g("'w", 4, 'down', 'enter', 'enter', .7 + .4 * k); see(pc, 'Connected to Linden 14 Guest', no='Could not'); see(pc, 'joins this network by itself'); g('sp'); e('joined 1'); g(2.5)
    e('late 0')
    e('joined 1'); see(pc, 'Connected to Kitchen'); g("'f"); see(pc, 'Forget Kitchen and its password?', pic='15_forget'); g("'n"); see(pc, 'What do you want'); g("'f", "'y"); see(pc, 'Not connected', pic='16_forgotten'); print(e('show'))
    e('mice 0'); g("'p"); see(pc, 'Looking for mice', pic='17_find'); see(pc, 'None found. Is it in pairing mode?', pic='18_no_mice')
    e('mice 1'); g("'r"); see(pc, 'bitra', pic='19_one_mouse'); g('esc'); e('mice 3'); g("'p"); see(pc, 'BT5.0 Mouse', pic='20_three_mice'); g('down', 'enter'); see(pc, 'Pairing with', pic='21_pairing')
    see(pc, 'Paired. Move the mouse', pic='22_paired'); see(pc, 'Connected to BT5.0 Mouse', no='Old mouse'); g('sp')
    for w, t in (1, 'no answer from the mouse'), (2, 'the mouse refused'), (3, 'that is not a mouse'): e('why %d' % w); g("'p"); see(pc, 'bitra'); g('enter'); see(pc, 'Could not pair: ' + t, 25, pic='23_failed_%d' % w); g('sp')
    e('why 0'); e('paired 3'); see(pc, 'This mouse needs pairing again: Find, then Pair', pic='24_needs_pairing'); e('paired 2'); see(pc, 'Paired with Old mouse, not connected now', pic='25_away')
    e('paired 1'); see(pc, 'Connected to Old mouse'); g("'m"); see(pc, 'Forget Old mouse?', pic='26_forget_mouse'); g("'y"); see(pc, 'No mouse paired', pic='27_no_mouse'); print(e('show'))
    e('dead 1'); see(pc, 'The Wi-Fi modem does not answer', 15, pic='28_dead'); g("'w", 21); see(pc, 'The Wi-Fi modem does not answer', pic='29_dead_search'); g('sp')
    g("'p", 15); see(pc, 'The modem does not answer', pic='30_dead_find'); g('sp'); e('dead 0'); e('joined 1'); see(pc, 'Connected to Kitchen')
    # nothing of a password in the guest's memory, neither ours nor the one that joined
    pc.do('save ' + OUT + '/mem.bin'); m = open(OUT + '/mem.bin', 'rb').read(); os.remove(OUT + '/mem.bin'); global good, bad
    for t in PW.encode(), b'wrong-one', b''.join(bytes([c, 0]) for c in b'made-up'): n = m.count(t); good += not n; bad += bool(n); print('ok  ' if not n else 'BAD ', 'copies of a password in the guest\'s memory:', n)
    g("'q"); see(pc, 'C:\\>', no='Wi-Fi', pic='31_left'); g("'ver", 'enter'); see(pc, 'MS-DOS Version 6.22'); pc.off(); e.p.kill(); os.remove(img)
    print('good %d, bad %d' % (good, bad))
if __name__ == '__main__': main()
