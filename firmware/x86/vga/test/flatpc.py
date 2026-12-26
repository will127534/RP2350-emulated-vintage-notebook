"""flatpc.py <port> <std|enh> <folder> : the session of flatpc.sh"""
import socket, shutil, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); f = s.makefile("r"); enh = sys.argv[2] == 'enh'; O = sys.argv[3]; n = 0
def c(*a):
    for x in a:
        s.sendall((x + "\n").encode()); r = f.readline().strip()
        if x.startswith(('until', 'stat', 'ports')): print(x, '->', r, flush=True)
def shot(name):
    global n; n += 1
    c("shot /dev/null"); shutil.copy(O + '/now.pgm', '%s/p_%02d_%s.pgm' % (O, n, name)); c("stat")
def alt(k): c("down 38", "key " + k, "up 38")
def go(x, y): c(*["mouse -100 100 0"] * 12); move(x, y - 599)          # (y down is -)
def move(dx, dy, b=0):
    while dx or dy:
        x = max(-3, min(3, dx)); y = max(-3, min(3, dy)); c("mouse %d %d %d" % (x, -y, b)); dx -= x; dy -= y
def run(p, ms): alt("21"); c("wait 300", "key 13", "wait 800", "type " + p + "\\n", "wait %d" % ms)
def close(ask=False):
    alt("3e"); c("wait 900")
    if ask: c("type n", "wait 1200")
c("until 60 C:\\>"); shot("dos"); c("type win /%s\\n" % ('3' if enh else 's'), "wait 15000"); shot("progman")
alt("21"); c("wait 500"); shot("menu"); c("key 01", "key 01", "wait 300")
run("winfile", 3000); shot("winfile")
alt("39"); c("wait 300", "type m", "wait 300")                          # move the window with the keyboard
for k in ["e050"] * 6 + ["e04d"] * 6: c("down " + k, "up " + k)
c("key 1c", "wait 900"); shot("moved"); alt("39"); c("wait 300", "type s", "wait 300")
for k in ["e04b"] * 5 + ["e048"] * 5: c("down " + k, "up " + k)
c("key 1c", "wait 900"); shot("sized"); alt("39"); c("wait 300", "type x", "wait 1500"); shot("full"); close()
run("notepad", 2500)
for i in range(12): c("type Line %d: the quick brown fox jumps over the lazy dog 0123456789.\\n" % i)
c("wait 600"); shot("notepad"); alt("39"); c("wait 300", "type x", "wait 1500")
for i in range(40): c("type %d jackdaws love my big sphinx of quartz\\n" % i)
shot("notepad_scrolled"); c("key e049", "key e049", "wait 500"); shot("notepad_up"); close(True)
run("write readme.wri", 4500); shot("write"); alt("39"); c("wait 300", "type x", "wait 1500")
for i in range(5): c("key e051", "wait 400")
shot("write_down"); close()
move(-150, 60); move(300, 120); c("wait 300"); shot("pointer")
run("command.com", 4000); c("type dir\\n", "wait 1500"); shot("dosbox_full"); c("save %s/end_box" % O)
if enh:
    alt("1c"); c("wait 3000"); shot("dosbox_window"); c("type dir c:\\windows\\n", "wait 2000"); shot("dosbox_window_dir")
    alt("1c"); c("wait 2500"); shot("dosbox_full_again"); c("save %s/end_box2" % O); alt("1c"); c("wait 2500"); shot("dosbox_window_again"); alt("1c"); c("wait 2500")
c("type exit\\n", "wait 3500"); shot("dosbox_gone")
run("control", 2500); shot("control"); close()
close(); shot("exit_dialog"); c("key 1c", "until 15 C:\\>", "wait 500"); shot("back_in_dos")
c("type win /%s\\n" % ('3' if enh else 's'), "wait 12000"); shot("second_start")
c("ports", "save %s/end" % O, "quit")
