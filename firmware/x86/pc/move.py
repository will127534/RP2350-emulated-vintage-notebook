"""move.py <port> <dx> <dy> [click|dbl|down|up] : moves the mouse in steps of 2 (no acceleration in Windows), then clicks"""
import socket,sys
s=socket.create_connection(("127.0.0.1",int(sys.argv[1]))); f=s.makefile("r")
def c(t): s.sendall((t+"\n").encode()); return f.readline()
x,y=int(sys.argv[2]),int(sys.argv[3]); a=sys.argv[4] if len(sys.argv)>4 else ""; held=1 if a=="up" else 0
while x or y:
    i=max(-2,min(2,x)); j=max(-2,min(2,y)); x-=i; y-=j; c("mouse %d %d %d"%(i,j,held))
for b in {"click":"10","dbl":"1010","down":"1","up":"0"}.get(a,""): c("mouse 0 0 "+b); c("wait 60")
