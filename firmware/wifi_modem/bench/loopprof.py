import collections,os,subprocess,re,sys
# loopprof.py <sym> <pcs> <elf> [func] : per-instruction profile of one function (lines with samples, plus neighbours)
sym={}
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)==3: sym[p[2]]=int(p[0],16)&~1
fn=sys.argv[4] if len(sys.argv)>4 else 'm68k_execute'
a0=sym[fn]; n=collections.Counter(); tot=0
for l in open(sys.argv[2]):
    p=l.split()
    if p[0]!='P': continue
    a=int(p[2],16); tot+=1
    if a0<=a<a0+0x600: n[a]+=1
hot=[a for a in n if n[a]*1000>=tot*2]; lo=min(hot); hi=max(hot)
OD=os.environ.get("OBJDUMP","arm-none-eabi-objdump")
d=subprocess.run([OD,'-d','--start-address=%#x'%(lo-4),'--stop-address=%#x'%(hi+8),sys.argv[3]],capture_output=True,text=True).stdout
for l in d.splitlines():
    m=re.match(r'\s*([0-9a-f]+):\s+(.*)',l)
    if m:
        a=int(m[1],16); print('%5.1f%%  %s'%(100*n.get(a,0)/tot,re.sub(r'\s+',' ',l.strip())[:86]))
print('total in range %.1f%%'%(100*sum(n.values())/tot))
