import lib, sys
p = lib.pc('on', 'win', 'r1', '-bat', '57 bat 83', port=7611); print(p.until(60, 'C:\\>')); p.do('apm')
print('DOS prompt idle rate', lib.rate(p, 5), p.do('apm'))
print('win /3', lib.desktop(p, '/3')); print(p.do('apm')); p.go(10); print(p.do('apm')); p.pic('desk'); print(p.do('log')); p.off()
