#!/usr/bin/env python3
"""fat16.py : hard-disk images with one FAT16 partition, without mtools
  fat16.py new  <img> <MB>            image of 16 heads x 63 sectors, MBR with our own boot code, one active FAT16 partition
  fat16.py ls   <img> [dir]
  fat16.py mkdir <img> <dir>
  fat16.py put  <img> <dir> <file> ...   copy files in (names are upper-cased; an existing file is replaced)
  fat16.py get  <img> <path> [out]
  fat16.py rm   <img> <path>
  fat16.py df   <img>
  fat16.py iso  <iso> <outdir>        unpack the root directory of an ISO 9660 image
  fat16.py fdget <floppy img> <NAME.EXT> <out>   a file from the root of a FAT12 floppy image
  fat16.py clone <img> <new> <MB> [dir to leave out ...]   the same bootable disk in another size
  fat16.py expand <in> <out>          unpack one Microsoft SZDD file (*.??_ of the Windows disks)
Never use it on an image while the emulator runs on it."""
import struct,sys,os,time
S=512; START=63
# MBR: move to 0000:0600, read the first partition's first sector by its CHS entry, jump to it
MBR=bytes.fromhex("fa31c08ed0bc007c8ed88ec0fbfcbe007cbf0006b90001f3a5ea1f060000"+"90"+
                  "bebe07b80102bb007c8a148a74018b4c02cd137205ea007c0000ebfe")
def ent(name,attr,cl,size,t=None):
    t=time.localtime(t); d=(t[0]-1980)<<9|t[1]<<5|t[2]; h=t[3]<<11|t[4]<<5|t[5]//2
    return struct.pack("<11sB10sHHHI",name,attr,b"",h,d,cl,size)
def n83(s):
    if s in(".",".."): return s.ljust(11).encode()
    b,_,e=s.upper().partition("."); assert 0<len(b)<9 and len(e)<4,s
    return (b.ljust(8)+e.ljust(3)).encode()
def chs(l): return bytes([(l//63)%16,(l%63+1)|((l//1008)>>8)<<6,(l//1008)&255])
class Fat:
    def __init__(s,fn,off=None):
        s.f=open(fn,"r+b" if os.access(fn,os.W_OK) else "rb")
        s.off=struct.unpack_from("<I",s.rd(0),0x1c6)[0] if off is None else off
        b=s.rd(s.off); s.bps,s.spc,res,s.nf,s.nr,ts,_,s.spf=struct.unpack_from("<HBHBHHBH",b,11)
        ts=ts or struct.unpack_from("<I",b,32)[0]
        s.fs=s.off+res; s.rs=s.fs+s.nf*s.spf; s.ds=s.rs+s.nr//16; s.n=(ts-(s.ds-s.off))//s.spc
        raw=s.rd(s.fs,s.spf); s.f12=s.n<4085
        s.fat=[(lambda v:v>>4 if c&1 else v&0xfff)(struct.unpack_from("<H",raw,c*3//2)[0]) for c in range(s.n+2)] if s.f12 else list(struct.unpack_from("<%dH"%(s.n+2),raw))
    def rd(s,l,n=1): s.f.seek(l*S); return s.f.read(n*S)
    def wr(s,l,d): s.f.seek(l*S); s.f.write(d)
    def flush(s):
        assert not s.f12; d=struct.pack("<%dH"%len(s.fat),*s.fat).ljust(s.spf*S,b"\0")
        for i in range(s.nf): s.wr(s.fs+i*s.spf,d)
        s.f.flush()
    def chain(s,c):
        r=[]
        while 1<c<(0xff0 if s.f12 else 0xfff0): r.append(c); c=s.fat[c]
        return r
    def secs(s,c): return list(range(s.rs,s.ds)) if c==0 else [s.ds+(k-2)*s.spc+i for k in s.chain(c) for i in range(s.spc)]
    def ents(s,c):
        for l in s.secs(c):
            b=s.rd(l)
            for o in range(0,S,32):
                if b[o]==0: return
                if b[o]!=0xe5 and b[o+11]!=15: yield l,o,b[o:o+32]
    def find(s,c,nm):
        for l,o,e in s.ents(c):
            if e[:11]==n83(nm) and not e[11]&8: return l,o,e
    def dir(s,p):
        c=0
        for q in p.replace("\\","/").strip("/").split("/"):
            if q:
                r=s.find(c,q); assert r and r[2][11]&16,"no directory "+q; c=struct.unpack_from("<H",r[2],26)[0]
        return c
    def alloc(s,n):
        r=[]
        for i in range(2,s.n+2):
            if len(r)==n: break
            if s.fat[i]==0: r.append(i)
        assert len(r)==n,"disk full"
        for a,b in zip(r,r[1:]+[0xffff]): s.fat[a]=b
        return r
    def add(s,c,e):
        for l in s.secs(c):
            b=bytearray(s.rd(l))
            for o in range(0,S,32):
                if b[o] in(0,0xe5): b[o:o+32]=e; s.wr(l,b); return
        assert c,"root full"
        k=s.alloc(1)[0]; s.fat[s.chain(c)[-1]]=k; s.wr(s.ds+(k-2)*s.spc,e.ljust(s.spc*S,b"\0"))
    def rm(s,c,nm):
        r=s.find(c,nm)
        if not r: return
        for k in s.chain(struct.unpack_from("<H",r[2],26)[0]): s.fat[k]=0
        b=bytearray(s.rd(r[0])); b[r[1]]=0xe5; s.wr(r[0],b)
    def put(s,d,nm,data,t=None):
        c=s.dir(d); s.rm(c,nm); cs=s.spc*S; r=s.alloc((len(data)+cs-1)//cs)
        for i,k in enumerate(r): s.wr(s.ds+(k-2)*s.spc,data[i*cs:i*cs+cs].ljust(cs,b"\0"))
        s.add(c,ent(n83(nm),0x20,r[0] if r else 0,len(data),t))
    def mkdir(s,p):
        up,_,nm=p.strip("/").rpartition("/"); c=s.dir(up)
        if s.find(c,nm): return
        k=s.alloc(1)[0]; s.wr(s.ds+(k-2)*s.spc,(ent(n83("."),16,k,0)+ent(n83(".."),16,c,0)).ljust(s.spc*S,b"\0")); s.add(c,ent(n83(nm),16,k,0))
    def get(s,p):
        up,_,nm=p.strip("/").rpartition("/"); r=s.find(s.dir(up),nm); assert r,"no file "+p
        c,z=struct.unpack_from("<HI",r[2],26); return b"".join(s.rd(s.ds+(k-2)*s.spc,s.spc) for k in s.chain(c))[:z]
def new(fn,mb):
    cyl=mb*2048//1008; tot=cyl*1008; ps=tot-START; spc=1
    while ps//spc>65000: spc*=2
    spc=max(spc,4 if mb>16 else 2 if mb>8 else 1)
    n=(ps-1-32)//spc; spf=(n+2)*2//S+1; f=open(fn,"wb"); f.truncate(tot*S)
    m=bytearray(MBR.ljust(S,b"\0")); m[446:462]=b"\x80"+chs(START)+bytes([6 if ps>65535 else 4])+chs(tot-1)+struct.pack("<II",START,ps); m[510:]=b"\x55\xaa"; f.write(m)
    b=struct.pack("<3s8sHBHBHHBHHHIIBBBI11s8s",b"\xeb\x3c\x90",b"MSDOS5.0",S,spc,1,2,512,0 if ps>65535 else ps,0xf8,spf,63,16,START,ps if ps>65535 else 0,0x80,0,0x29,0x19920406,b"VNB386     ",b"FAT16   ")
    b=(b+b"\xeb\xfe").ljust(510,b"\0")+b"\x55\xaa"; f.seek(START*S); f.write(b)
    for i in(0,1): f.seek((START+1+i*spf)*S); f.write(b"\xf8\xff\xff\xff")
    f.seek((START+1+2*spf)*S); f.write(ent(b"VNB386     ",8,0,0)); f.close(); print(fn,tot*S,"bytes, cluster",spc*S)
def clone(a,b,mb,skip):
    new(b,mb); A,B=Fat(a),Fat(b); o,n=A.rd(A.off),B.rd(B.off)
    # MS-DOS's boot sector: its code from the old one, the disk's figures from the new one. IO.SYS, the first entry, comes first here too
    B.wr(B.off,o[:11]+n[11:62]+o[62:]); label=B.rd(B.rs)[:32]; B.wr(B.rs,bytes(S))
    def tree(p):
        for _,_,e in list(A.ents(A.dir(p))):
            nm=(e[:8].decode("latin1").rstrip()+"."+e[8:11].decode("latin1").rstrip()).rstrip("."); q=(p+"/"+nm).strip("/")
            if e[11]&8 or nm in(".","..","") or q.upper() in skip: continue
            if e[11]&16: B.mkdir(q); tree(q)
            else:
                B.put(p,nm,A.get(q)); l,i,x=B.find(B.dir(p),nm); d=bytearray(B.rd(l)); d[i+11:i+26]=e[11:26]; B.wr(l,d)	# attributes and dates too
    tree(""); B.add(0,label); B.flush(); print("%.1f MB used"%(sum(1 for x in B.fat[2:] if x)*B.spc*S/1e6))
def isofiles(fn):
    d=open(fn,"rb").read(); r=d[16*2048+156:16*2048+190]; e,z=struct.unpack_from("<I",r,2)[0],struct.unpack_from("<I",r,10)[0]
    p=e*2048
    while p<e*2048+z:
        l=d[p]
        if l==0: p=(p//2048+1)*2048; continue
        x,y=struct.unpack_from("<I",d,p+2)[0],struct.unpack_from("<I",d,p+10)[0]; nm=d[p+33:p+33+d[p+32]]
        if d[p+32]>1 and not d[p+25]&2: yield nm.decode("latin1").split(";")[0].rstrip("\0."),d[x*2048:x*2048+y]
        p+=l
def expand(d):
    assert d[:8]==b"SZDD\x88\xf0\x27\x33","not SZDD"; n=struct.unpack_from("<I",d,10)[0]
    w=bytearray(b" "*4096); p=4080; o=bytearray(); i=14
    while len(o)<n and i<len(d):
        f=d[i]; i+=1
        for b in range(8):
            if len(o)>=n or i>=len(d): break
            if f>>b&1: r=[d[i]]; i+=1; o+=bytes(r); w[p]=r[0]; p=(p+1)&4095
            else:
                a=d[i]|(d[i+1]&0xf0)<<4; l=(d[i+1]&15)+3; i+=2
                for k in range(l): c=w[(a+k)&4095]; o.append(c); w[p]=c; p=(p+1)&4095
    return bytes(o[:n])
if __name__=="__main__":
    if len(sys.argv)<3: sys.exit(__doc__)
    c,a=sys.argv[1],sys.argv[2:]
    if c=="new": new(a[0],int(a[1]))
    elif c=="iso":
        os.makedirs(a[1],exist_ok=True); n=0
        for nm,d in isofiles(a[0]): open(os.path.join(a[1],os.path.basename(nm)),"wb").write(d); n+=1
        print(n,"files")
    elif c=="clone": clone(a[0],a[1],int(a[2]),[x.upper() for x in a[3:]])
    elif c=="expand": open(a[1],"wb").write(expand(open(a[0],"rb").read()))
    elif c=="fdget": open(a[2],"wb").write(Fat(a[0],0).get(a[1]))
    else:
        F=Fat(a[0])
        if c=="ls":
            for _,_,e in F.ents(F.dir(a[1] if len(a)>1 else "")): print(e[:8].decode("latin1"),e[8:11].decode("latin1"),"<DIR>" if e[11]&16 else struct.unpack_from("<I",e,28)[0],"%02x"%e[11])
        elif c=="mkdir": F.mkdir(a[1]); F.flush()
        elif c=="put":
            for x in a[2:]: F.put(a[1],os.path.basename(x),open(x,"rb").read(),os.path.getmtime(x))
            F.flush()
        elif c=="get": (open(a[2],"wb") if len(a)>2 else sys.stdout.buffer).write(F.get(a[1]))
        elif c=="rm": up,_,nm=a[1].strip("/").rpartition("/"); F.rm(F.dir(up),nm); F.flush()
        elif c=="df": u=sum(1 for x in F.fat[2:] if x); print("%d of %d clusters of %d bytes used: %.1f of %.1f MB"%(u,F.n,F.spc*S,u*F.spc*S/1e6,F.n*F.spc*S/1e6))
