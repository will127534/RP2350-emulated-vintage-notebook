import bisect,collections,sys
# pcprof.py <sym> <pcs.txt> [n] : where each core's program counter was, by function
s=[]
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)==3 and p[1] in 'tTwW': s.append((int(p[0],16)&~1,p[2]))
s.sort(); k=[a for a,_ in s]; top=int(sys.argv[3]) if len(sys.argv)>3 else 16
for c in (1,2):
    n=collections.Counter(); reg=collections.Counter()
    for l in open(sys.argv[2]):
        p=l.split()
        if p and p[0]=='P':
            a=int(p[c],16); i=bisect.bisect(k,a)-1; n[s[i][1] if 0x10000000<=a<0x21000000 else hex(a)]+=1
            reg['flash' if a<0x20000000 else 'ram' if a<0x21000000 else 'other']+=1
    t=sum(n.values()); print('core',c-1,t,dict(reg)); [print('  %5.1f%% %s'%(100*v/t,f)) for f,v in n.most_common(top)]
    ops=sum(v for f,v in n.items() if f.startswith('m68k_op_')); print('  --- all m68k_op_* handlers: %.1f%%'%(100*ops/t))
