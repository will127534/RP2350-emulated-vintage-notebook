"""net.py <on|off> <image> <port>: on line with LSPPP over the fake modem (real time), 120 KB by HTTP from the Pi itself, three times"""
import http.server, lib, os, sys, threading, time, hashlib
w, im, port = sys.argv[1], sys.argv[2], int(sys.argv[3]); tag = '%s %-5s' % (w, im)
data = b''.join(hashlib.md5(b'%d' % i).digest() for i in range(7680)); got = []
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        t = time.time(); s.send_response(200); s.send_header('Content-Length', str(len(data))); s.end_headers(); s.wfile.write(data); got.append(t)
    def log_message(s, *a): pass
hs = http.server.HTTPServer(('127.0.0.1', port + 200), H); threading.Thread(target=hs.serve_forever, daemon=True).start()
p = lib.pc(w, im, 'net_%s_%s' % (w, im), port=port, modem=port + 100); p.until(60, 'C:\\>')
p.go(1, "'online", 'enter'); print(p.until(30, 'type OFFLINE')[:30], flush=True); p.go(1); w == 'on' and p.do('apm')
for i in range(3):
    p.go("'cls", 'enter', .3); t = time.time(); p.go("'htget -o c:\\temp\\x http://127.0.0.1:%d/x" % (port + 200), 'enter')
    while time.time() - t < 25:
        p.go(.1); x = p.text().rstrip()
        if x.endswith('>') and x.count('\n') > 1: break
    print(tag, 'page asked for %.2f s after Enter, ready at %.2f s' % (got[-1] - t if len(got) > i else -1, time.time() - t), flush=True)
if w == 'on': print(p.do('apm').split('since the last')[1])
print(p.do('com')[:300]); p.go("'offline", 'enter', 2); p.off(); time.sleep(.5)
sys.path.insert(0, lib.HERE + '/../../ref'); import fat16
print(tag, 'file right:', fat16.Fat('net_%s_%s/hd.img' % (w, im)).get('TEMP/X') == data)
