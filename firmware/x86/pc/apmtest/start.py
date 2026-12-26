"""start.py <on|off> <image> <3|s> <port> [mips]: only the start of Windows, seen every 40 ms; with APM the rest within it"""
import lib, sys
w, im, m, port = sys.argv[1:5]; mips = float((sys.argv[5:] or [4])[0])
p = lib.pc(w, im, 'st_%s_%s_%s_%s' % (w, im, m, port), port=int(port), mips=mips); p.until(60, 'C:\\>'); p.go(2)
s, n = lib.desktop(p, '/' + m); print(w, im, '/' + m, 'mips %g: %.3f s, %.3f M instructions, so %.3f s not computing' % (mips, s, n, s - n / mips), flush=True); p.off()
