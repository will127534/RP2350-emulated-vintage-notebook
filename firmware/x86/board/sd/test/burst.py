"""burst.py <n> [stop]: waits until the PC has written n sectors to the card in this run and returns at once (then comes reset.sh); stop: sets the flag the power switch sets"""
import os, sys, time
n = int(sys.argv[1]); stop = len(sys.argv) > 2; sys.argv = ['x']
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../..')
from probe import rd, wr
S = {l.split()[2]: int(l.split()[0], 16) for l in open('pcboot_ram.nm') if len(l.split()) == 3}
st = lambda: rd(S['pcdisk_stat'], 37)
t = time.time()
while True:
    a = st()
    if a[21] >= n and a[1] in (1, 2): break
    if time.time() - t > 40: sys.exit('no burst: %d sectors written' % a[21])
b = st(); print('in the burst: %d, then %d sectors written' % (a[21], b[21]))
if stop:
    wr(S['pcdisk_stop'], [1]); a = st(); time.sleep(.5); b = st()
    print('power-off flag set: parked %d, state %d; sectors written at once after it %d, half a second later %d' % (a[31], a[1], a[21], b[21]))
