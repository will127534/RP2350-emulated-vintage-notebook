#!/usr/bin/env python3
"""pk.py <port> <hexaddr> <len> ... : memory of the test Mac, 16 bytes a line"""
import socket,sys
s=socket.create_connection(("127.0.0.1",int(sys.argv[1]))); f=s.makefile("r")
for i in range(2,len(sys.argv),2):
    a=int(sys.argv[i],16); n=int(sys.argv[i+1])
    for o in range(0,n,64):
        s.sendall(("peek %x %d\n"%(a+o,min(64,n-o))).encode()); r=f.readline().split()[1:]
        for k in range(0,len(r),16): print("%06x: %s"%(a+o+k," ".join(r[k+j]+r[k+j+1] for j in range(0,min(16,len(r)-k),2))))
    print()
