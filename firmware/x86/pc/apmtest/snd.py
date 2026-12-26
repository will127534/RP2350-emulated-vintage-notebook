"""snd.py <on|off> <image> <3|s> <port>: what Windows plays at its start, and then Control Panel's Test sound at rest: file s.wav; compare with ../sndtest/wavcheck.py or cmp"""
import lib, sys, hashlib, struct
w, im, m, port = sys.argv[1:5]; o = 'snd_%s_%s_%s' % (w, im, m)
p = lib.pc(w, im, o, port=int(port)); p.until(60, 'C:\\>'); p.go(1); p.do('wav %s/s.wav' % o); p.go("'win /" + m, 'enter', 10); print(p.do('wav -')[:200])
p.do('wav %s/t.wav' % o); p.go('alt-f', "'r", .5, "'soundrec c:\\windows\\chord.wav", 'enter', 5, 'alt-f', 'esc', 'esc', 'tab', 'tab', 'tab', 'sp', 3, '=rec'); print(p.do('wav -')[:200]); p.off()
def sig(f):
    d = open(o + '/' + f, 'rb').read()[44:]; s = struct.unpack('<%dh' % (len(d) // 2), d); a = [i for i, x in enumerate(s) if abs(x) > 60]
    return 'silent' if not a else '%d samples from first to last sound, peak %d, md5 of them %s' % (a[-1] - a[0] + 1, max(map(abs, s)), hashlib.md5(struct.pack('<%dh' % (a[-1] - a[0] + 1), *s[a[0]:a[-1] + 1])).hexdigest()[:12])
print(o, 'start:', sig('s.wav')); print(o, 'chord:', sig('t.wav'))
