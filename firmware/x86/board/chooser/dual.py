#!/usr/bin/env python3
"""dual.py: Mac, PC and chooser in one 16 MB flash (README.md, dual.h).
  build                                   the chooser: <B>/chooser/chooser.elf, chooser.nm
  make <mac.elf> <pc.elf> <chooser.elf> <folder>    check everything, then write the files dual.sh flashes:
        dual.bin  the whole flash;  pc.bin  the PC alone, for its place;  chooser.bin  chooser + info;  mac_back.bin  the Mac's own first sector, to take the chooser out
  solo <pc.elf or .bin> <chooser.elf> <folder>      the chooser with only the PC at the start of the flash, to try the chooser: solo.bin, chooser.bin
The Mac's ELF is taken as it is. Two things differ in flash: the reset vector (4 bytes at 10000004), and the PC lies where the Mac's start-up disk has nothing."""
import hashlib, os, struct, sys
CHOOSER, INFO, LAST, END = 0xfe0000, 0xffe000, 0xfff000, 0x1000000
MAGIC, XIP = 0x4c415544, 0x10000000

def stop(s): sys.exit('dual.py: ' + s)

def elf(path, names=(), never=()):
    """flash contents from 10000000 on (gaps ff), and symbols"""
    d = open(path, 'rb').read()
    if d[:4] != b'\x7fELF': stop(path + ' is not an ELF')
    phoff, shoff = struct.unpack_from('<II', d, 28)
    phn, _, shn = struct.unpack_from('<HHH', d, 44)
    out = bytearray()
    for i in range(phn):
        t, off, _, pa, fsz = struct.unpack_from('<5I', d, phoff + 32 * i)
        if t != 1 or not fsz: continue
        a = pa - XIP
        if not 0 <= a < END or a + fsz > END: stop('%s: a segment at %08x' % (path, pa))
        if len(out) < a + fsz: out += b'\xff' * (a + fsz - len(out))
        out[a:a + fsz] = d[off:off + fsz]
    sym = {}
    sec = [struct.unpack_from('<10I', d, shoff + 40 * i) for i in range(shn)]
    for s in sec:
        if s[1] != 2: continue
        st = d[sec[s[6]][4]:sec[s[6]][4] + sec[s[6]][5]]
        for o in range(s[4], s[4] + s[5], 16):
            n, v = struct.unpack_from('<II', d, o)
            n = st[n:st.index(b'\0', n)].decode()
            if n in names: sym[n] = v
            if n in never: stop('%s has %s: it can write to the flash, where the PC lies' % (path, n))
    for n in names:
        if n not in sym: stop('%s has no %s' % (path, n))
    return out, sym

def hole(img):
    """the longest run of free blocks on an HFS volume: (offset, length)"""
    m = img[1024:1186]
    if m[:2] != b'BD': stop('the Mac\'s start-up disk is not a bare HFS volume')
    n, size = struct.unpack('>HI', m[18:24]); vbm, = struct.unpack('>H', m[14:16]); first, = struct.unpack('>H', m[28:30])
    best, i = (0, 0), 0
    used = lambda b: img[vbm * 512 + (b >> 3)] >> (7 - (b & 7)) & 1
    while i < n:
        j = i
        while j < n and not used(j): j += 1
        best = max(best, (j - i, i)); i = j + 1
    a, l = first * 512 + best[1] * size, best[0] * size
    return a, l

def unsigned(img, what):
    """the boot ROM's block loop: nothing in it may cover the vector table with a hash or a signature, or give another entry point"""
    first = img.find(b'\xd3\xde\xff\xff', 0, 4096); at, seen = first, []
    if first < 0: stop(what + ': no block loop')
    while True:
        o = at + 4
        while True:
            t = img[o]
            n = struct.unpack_from('<H', img, o + 1)[0] if t & 0x80 else img[o + 1]
            if t == 0xff: break			# LAST
            seen.append(t)
            if t not in (0x42, 0xfe): stop('%s: item %02x in a block at %x: only an image type is expected (hash 47, 4b, signature 09)' % (what, t, at))
            o += 4 * n
        at += struct.unpack_from('<i', img, o + 4)[0]
        if at == first: return seen
        if not 0 <= at < len(img) or img[at:at + 4] != b'\xd3\xde\xff\xff' or len(seen) > 20: stop(what + ': broken block loop')

def info(mac_reset, pc_at, pc_size):
    w = (MAGIC, mac_reset, pc_at, pc_size)
    return struct.pack('<5I', *w, ~(w[0] ^ w[1] ^ w[2] ^ w[3]) & 0xffffffff)

def chooser(path):
    c, s = elf(path, ('chooser_entry',))
    if any(x != 0xff for x in c[:CHOOSER]) or len(c) > INFO: stop('the chooser is not where dual.h says')
    return bytes(c[CHOOSER:]), s['chooser_entry'] | 1

def vector(img, what):
    sp, pc = struct.unpack_from('<II', img)
    if sp >> 20 != 0x200 or pc >> 24 != 0x10 or not pc & 1: stop(what + ': no vector table at its start')
    return pc

def tail(c, i):				# the chooser, then its info: from fe0000 to the end of the info sector
    return (c + b'\xff' * (INFO - CHOOSER - len(c)) + i).ljust(LAST - CHOOSER, b'\xff')

def make(mac, pc, cho, out):
    m, s = elf(mac, ('umac_disc', 'umac_rom'), ('flash_range_program', 'flash_range_erase', 'flash_do_cmd', 'flash_do_cmd_cs'))
    h = hashlib.sha256(open(mac, 'rb').read()).hexdigest()
    print('Mac ELF %s; block loop items %s' % (h[:16], ' '.join('%02x' % t for t in unsigned(m, mac))))
    p, _ = elf(pc)
    c, entry = chooser(cho)
    reset = vector(m, mac); vector(p, pc)
    if len(m) > CHOOSER: stop('the Mac image ends at %x, behind the chooser\'s place %x' % (len(m), CHOOSER))
    d = s['umac_disc'] - XIP
    a, l = hole(m[d:s['umac_rom'] - XIP])
    lo, hi = (d + a + 4095) & -4096, (d + a + l) & -4096
    if any(m[lo:hi]): stop('the free part of the Mac\'s disk is not all zero: something is there')
    if hi - lo > 0xc00000: hi = lo + 0xc00000	# three windows of 4 MB
    print('Mac: %d bytes, reset %08x; free on its disk: %x..%x = %d bytes; PC: %d bytes, %d to spare; chooser %d bytes, entry %08x' % (
        len(m), reset, lo, hi, hi - lo, len(p), hi - lo - len(p), len(c), entry))
    if len(p) > hi - lo: stop('the PC does not fit (built with DISK_AT=0x10067000? disks smaller or on the card?)')
    f = bytearray(b'\xff' * END)
    f[:len(m)] = m
    f[lo:hi] = bytes(hi - lo)			# as the Mac's ELF has it
    f[lo:lo + len(p)] = p
    struct.pack_into('<I', f, 4, entry)
    t = tail(c, info(reset, lo, hi - lo))
    f[CHOOSER:LAST] = t
    diff = [i for i in range(0, len(m), 4) if f[i:i + 4] != m[i:i + 4] and not lo <= i < hi]
    if diff != [4]: stop('changed more of the Mac than its reset vector: %s' % diff[:5])
    w = lambda n, b: open(os.path.join(out, n), 'wb').write(b)
    os.makedirs(out, exist_ok=True)
    w('dual.bin', f); w('chooser.bin', t); w('mac_back.bin', m[:4096])
    w('vector.bin', bytes(f[:4096]))		# the Mac's first sector with the reset vector at this chooser's entry: goes with every new chooser
    w('pc.bin', p + b'\xff' * (-len(p) % 4096))
    w('pc.at', b'0x%08x\n' % (XIP + lo))
    w('mac_lo.bin', bytes(f[:lo])); w('mac_hi.bin', bytes(f[hi:CHOOSER])); w('mac_hi.at', b'0x%08x\n' % (XIP + hi))	# the Mac without the PC's place, for `dual.sh <out> mac`

def solo(pc, cho, out):
    p = open(pc, 'rb').read() if pc.endswith('.bin') else bytes(elf(pc)[0])
    c, entry = chooser(cho)
    reset = vector(p, pc)
    os.makedirs(out, exist_ok=True)
    f = bytearray(p[:4096]); struct.pack_into('<I', f, 4, entry)
    open(os.path.join(out, 'solo.bin'), 'wb').write(f)
    open(os.path.join(out, 'solo_back.bin'), 'wb').write(p[:4096])
    # the PC stands in the Mac's place; at pc_at there is nothing, so that the choice "PC" falls back to it as well
    open(os.path.join(out, 'chooser.bin'), 'wb').write(tail(c, info(reset, 0xd00000, 0x1000)))
    print('solo: PC reset %08x, chooser %d bytes, entry %08x' % (reset, len(c), entry))

def build():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
    import build as b
    here = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/')
    env = dict(os.environ, PATH=os.pathsep.join([b.G, b.CMAKE, b.NINJA, os.environ['PATH']]))
    o = b.B + '/chooser'
    b.run([b.CMAKE + '/cmake', '-G', 'Ninja', '-S', here, '-B', o, '-DCMAKE_BUILD_TYPE=Release', '-DPICO_SDK_PATH=' + b.SDK, *b.PIOASM, '-DPICO_NO_PICOTOOL=1'], env=env)
    print(b.run([b.CMAKE + '/cmake', '--build', o], env=env)[-400:])
    print(b.run([b.G + 'arm-none-eabi-size', o + '/chooser.elf']))
    open(o + '/chooser.nm', 'w').write(b.run([b.G + 'arm-none-eabi-nm', o + '/chooser.elf']))		# the addresses for ch.py key and shot

if __name__ == '__main__':
    a = sys.argv[1:]
    if a[:1] == ['build']: build()
    elif a[:1] == ['make'] and len(a) == 5: make(*a[1:])
    elif a[:1] == ['solo'] and len(a) == 4: solo(*a[1:])
    else: sys.exit(__doc__)
