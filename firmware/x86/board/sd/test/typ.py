"""typ.py <words> (beside pc.py): keys from the probe as if from the notebook's keyboard. @alt+f = a key with alt, @enter, @wait2 = 2 s; anything else is typed letter by letter"""
import subprocess, sys, time
SH = dict(zip('!@#$%^&*()_+{}|:"~<>?', "1234567890-=[]\\;'`,./"))
def press(k, *m): subprocess.run([sys.executable, 'pc.py', 'ram', 'press', k, *m], check=True); time.sleep(.12)
for w in sys.argv[1:]:
    if w.startswith('@wait'): time.sleep(float(w[5:])); continue
    if w.startswith('@'): *m, k = w[1:].split('+'); press(k, *m); continue
    for c in w:
        if c == ' ': press('space')
        elif c in SH: press(SH[c], 'shift')
        elif c.isupper(): press(c.lower(), 'shift')
        else: press(c)
