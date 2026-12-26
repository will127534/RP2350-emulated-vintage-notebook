import sys,re
# compact view: only what differs. show.py file regex [n]
t=open(sys.argv[1]).read().split('\n'); n=int(sys.argv[3]) if len(sys.argv)>3 else 5
for i,l in enumerate(t):
    if ', group ' in l and re.search(sys.argv[2],l):
        n-=1
        if n<0: break
        print(l.strip()); a=[re.split(r'[ |]+',t[i+k].strip()) for k in (1,2,3)]; [x.append("") for x in a if len(x)<24]; [x.append("") for x in a if len(x)<24]
        print('   in  ',a[0][2],'sw',a[0][4],'tw',a[0][6],' '.join(a[0][11:14]),'mem',a[0][20])
        for k in range(1,len(a[1])):
            if a[1][k]!=a[2][k]: print('      %-6s real %s ours %s'%(a[1][k-1] if k<11 or k in(20,22) else 'ST%d'%(k-11) if k<19 else k,a[1][k],a[2][k]))
        print('   real sw',a[1][4],a[1][11],a[1][12])
