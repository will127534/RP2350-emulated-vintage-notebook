import socket
s=socket.create_connection(("127.0.0.1",7001)); f=s.makefile("r")
def pk(a,n):
    o=b""
    while n>0:
        k=min(n,64); s.sendall(f"peek {a:x} {k}\n".encode()); o+=bytes(int(x,16) for x in f.readline().split()[1:]); a+=k; n-=k
    return o
L=lambda b,i=0:int.from_bytes(b[i:i+4],"big")
ut=L(pk(0x11c,4))&0xffffff; cnt=int.from_bytes(pk(0x1d2,2),"big"); t=pk(ut,cnt*4); rom=open("rom_4096_800x600.bin","rb").read()
def mem(a,n):
    a&=0xffffff
    return rom[a&0x1ffff:(a&0x1ffff)+n] if 0x400000<=a<0x500000 else pk(a,n)
for i in range(cnt):
    h=L(t,i*4)&0xffffff
    if not h: continue
    d=L(pk(h,4))&0xffffff; dce=pk(d,40); fl=int.from_bytes(dce[4:6],"big"); p=L(dce,0)&0xffffff
    if fl&0x40: p=L(pk(p,4))&0xffffff
    b=mem(p,34) if p else b""; nm=b[19:19+b[18]].decode("latin1") if b and b[18]<16 else "?"
    print(i,f"ref {-i-1} drv {L(dce,0):08x} flags {fl:04x} {nm}")
