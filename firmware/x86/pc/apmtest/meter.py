"""meter.py <3|s> [on|off]: Control Panel > Power with three battery states; pictures m<mode>_*.png"""
import lib, sys
UP = 62	# the open window asks once a minute (POWER.H)
m = sys.argv[1]; w = (sys.argv[2:] or ['on'])[0]
p = lib.pc(w, 'win', 'm' + m, '-bat', '57 bat 83', port=7612 if m == '3' else 7613, mips=8); p.until(60, 'C:\\>')
p.go("'win /" + m, 'enter', 14, 'alt-f', "'r", .5, "'control.exe", 'enter', 5, '=panel')
if w == 'on': print('at the desktop', p.do('apm'))
p.go('alt-s', 1, '=menu', *['down'] * 9, 'enter', 3, '=m1')
if w == 'on':
    p.do('bat 25 bat'); p.go(UP, '=m2'); p.do('bat 88 chg'); p.go(UP, '=m3'); print(p.do('apm'))
p.off()
