"""colours.py <port> <log>: with modes.py's floppy: 16-colour picture in mode 12h: the 16 colours, text on them, thin lines, chessboards"""
import socket, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); f = s.makefile("r")
def c(x):
    s.sendall((x + "\n").encode()); return f.readline().strip()
c("rec " + sys.argv[2]); c("int10 3")
for r in range(16):
    for a in range(16):
        c("int10 200 0 0 %x" % (r << 8 | a * 5))
        for ch in "Text ": c("int10 %x %x 1" % (0x900 | ord(ch), r << 4 | a)); c("int10 200 0 0 %x" % (r << 8 | (a * 5 + "Text ".index(ch) + 1)))
c("int10 1003 1"); c("frame attrs"); c("int10 1003 0"); c("frame attrs16"); print(c("recstop"))
