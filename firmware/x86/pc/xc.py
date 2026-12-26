#!/usr/bin/env python3
"""xc.py <port> <command> ... : send commands to a running refbench / our own bench (one line each) and print the answers"""
import socket,sys
s=socket.create_connection(("127.0.0.1",int(sys.argv[1]))); f=s.makefile("r")
for c in sys.argv[2:]:
    s.sendall((c+"\n").encode()); print(c,"->",f.readline().strip(),flush=True)
