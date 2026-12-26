"""chordcheck.py <chord.wav> <recording> ... : (needs numpy) where a sound file is found in a recording, and how loud; for win.sh with WAVE=1. The Sound Blaster plays it at 1/45 us;
0.586 = its full level (SB_GAIN / 256)"""
import numpy as np, wave, sys
def rd(f):
    w=wave.open(f); r,b,c,n=w.getframerate(),w.getsampwidth(),w.getnchannels(),w.getnframes(); d=np.frombuffer(w.readframes(n),np.uint8 if b==1 else np.int16).astype(float)[::c]
    return r,(d-128)*256 if b==1 else d
r,c=rd(sys.argv[1]); print(r,len(c)/r)
r=1e6/45; n=int(len(c)*22200/r); c=np.interp(np.arange(n)*r/22200,np.arange(len(c)),c)
for f in sys.argv[2:]:
    _,x=rd(f); N=1<<int(np.ceil(np.log2(len(x)+n))); k=np.fft.irfft(np.fft.rfft(x,N)*np.conj(np.fft.rfft(c,N)))[:len(x)-n]/(c@c)
    out=[]
    for _ in range(5):
        i=int(np.argmax(np.abs(k))); out.append((round(i/22200,3),round(k[i],3))); k[max(0,i-9000):i+9000]=0
    print(f,'chord found at (s, share of the file\'s amplitude):',out)
