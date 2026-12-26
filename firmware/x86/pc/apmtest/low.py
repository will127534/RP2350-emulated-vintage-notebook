"""low.py: battery low, one event and Windows' message; then a DOS box in enhanced mode, Ctrl-Alt-Del and Windows again"""
import lib
p = lib.pc('on', 'win', 'low', '-bat', '30 bat 40', port=7614, mips=8); p.until(60, 'C:\\>')
p.go("'win /3", 'enter', 14); p.do('bat 9 bat 5'); p.go(4, '=low1'); print(p.do('apm')); p.go('enter', 3, '=low2', 6)
p.do('bat 60 ac'); p.go(4, '=low3'); print(p.do('apm'))
p.go('alt-f', "'r", .5, "'command.com", 'enter', 5); print(p.text()[-200:]); p.do('apm'); p.go(8); print('DOS box, full screen, at its prompt:', p.do('apm')); print('chkdsk' in p.cmd('ver', 20) or p.text())
p.do('down 1d'); p.do('down 38'); p.do('key 153'); p.go(1, '=cad'); p.do('up 38'); p.do('up 1d'); p.go(1); p.do('key 1c'); p.do('reset'); print(p.until(60, 'C:\\>')); print(p.do('apm'))
p.go("'win /3", 'enter', 14, '=again'); print(p.do('apm')); p.off()
