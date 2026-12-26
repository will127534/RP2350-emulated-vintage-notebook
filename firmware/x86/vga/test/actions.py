"""actions.py <port> : from the DOS prompt: Windows (standard mode), then the same keyboard actions whatever the driver, each up to a quiet
screen; prints the instructions each took. For cost.c."""
import socket, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); f = s.makefile("r")
def c(*a):
    for x in a:
        s.sendall((x + "\n").encode()); r = f.readline().strip()
    return r
def alt(k): c("down 38", "key " + k, "up 38")
def q(n): print("%-14s %s" % (n, c("quiet " + n)), flush=True)
mode = sys.argv[2] if len(sys.argv) > 2 else "/s"
c("wait 9000", "frame dos", "type win " + mode + "\\n"); c("wait %d" % (3000 if mode == "/s" else 20000)); q("start")
c("wait 4000"); q("settled")
if mode == "/s":
    alt("21"); q("menu opens"); c("key 01", "key 01"); q("menu closes")
    alt("21"); c("key 13"); q("run dialog"); c("type winhelp"); q("typed name"); c("key 1c"); c("wait 1500"); q("help opens")
    alt("39"); c("key 2d"); q("maximized"); alt("39"); c("key 13"); q("restored")
    alt("3e"); q("closed")
    alt("21"); c("key 13", "type notepad win.ini"); q("typed name2"); c("key 1c", "wait 1500"); q("notepad opens")
    alt("39"); c("key 2d"); q("maximized2")
    for i in range(3): c("key e051"); q("page down %d" % i)
    for i in range(3): c("key e050"); q("line down %d" % i)
    alt("3e"); q("closed2")
if mode == "/3":
    alt("21"); c("key 13", "type command\\n", "wait 9000", "frame dosbox"); alt("1c"); c("wait 7000", "frame windowed"); c("type dir\\n", "wait 9000", "frame dir in it", "type exit\\n", "wait 5000", "frame exit")
print(c("recstop"))
