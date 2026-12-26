"""session.py <port> : with Program Manager on the screen (win.sh): a menu, a window dragged by its title, Write with text, Paintbrush,
Control Panel's colours, a DOS box and back; a frame mark after each"""
import socket, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); f = s.makefile("r")
def c(*a):
    for x in a:
        s.sendall((x + "\n").encode()); r = f.readline().strip()
    return r
def alt(k): c("down 38", "key " + k, "up 38")
def move(dx, dy, b=0):
    while dx or dy:
        x = max(-4, min(4, dx)); y = max(-4, min(4, dy)); c("mouse %d %d %d" % (x, y, b)); dx -= x; dy -= y
def run(prog, ms):
    alt("21"); c("key 13", "wait 700", "type " + prog + "\\n", "wait %d" % ms)
part = sys.argv[2] if len(sys.argv) > 2 else "all"
if part in ("all", "1"):
    c("wait 300"); alt("21"); c("wait 700", "frame menu", "key 01", "key 01")
    move(0, -int(sys.argv[3]) if len(sys.argv) > 3 else -180); c("frame pointer"); c("mouse 0 0 1"); move(-40, 60, 1); c("frame dragging"); move(60, 20, 1); c("mouse 0 0 0", "wait 800", "frame dragged")
    run("write", 3500)
    c("type The quick brown fox jumps over the lazy dog.\\nHamburgefonstiv 0123456789\\n", "wait 800", "frame write"); alt("3e"); c("wait 700", "frame ask", "type n", "wait 1500")
if part in ("all", "2"):
    run("pbrush", 4000); c("frame pbrush"); move(-20, 60); c("mouse 0 0 1"); move(90, 40, 1); move(-60, 30, 1); c("mouse 0 0 0", "wait 500", "frame painted"); alt("3e"); c("wait 700", "type n", "wait 1500")
    run("control", 3000); c("frame control"); c("key 1c", "wait 2500", "frame colors", "key 01", "wait 800"); alt("3e"); c("wait 1500")
    run("command.com", 4000); c("type dir\\n", "wait 1500", "frame dosbox", "type exit\\n", "wait 3000", "frame back")
print(c("recstop"))
