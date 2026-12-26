"""fatcheck.py: a chkdsk for the PC's drive C:. check(read) wants read(lba, n) -> bytes and prints what is wrong with the FAT16 file system: the two FATs, every
chain against the length in its folder entry, clusters in two files, clusters in none. By itself (Pi or PC): fatcheck.py <image> [/DIR/FILE | =list.txt ...]"""
import struct, sys
def check(read, show=()):
    m = read(0, 1); p = struct.unpack_from('<I', m, 454)[0]; b = read(p, 1); bad = []
    spc = b[13]; res, nf, nr, ts = struct.unpack_from('<HBHH', b, 14); spf = struct.unpack_from('<H', b, 22)[0]; ts = ts or struct.unpack_from('<I', b, 32)[0]
    fs = p + res; rs = fs + nf * spf; ds = rs + nr // 16; n = (ts - (ds - p)) // spc
    if m[510:] != b'\x55\xaa' or b[510:] != b'\x55\xaa': bad.append('no 55 AA')
    f1 = b''.join(read(fs + i, min(32, spf - i)) for i in range(0, spf, 32)); f2 = b''.join(read(fs + spf + i, min(32, spf - i)) for i in range(0, spf, 32))
    if f1 != f2: bad.append('the two FATs differ in sectors %s' % [i for i in range(spf) if f1[i * 512:i * 512 + 512] != f2[i * 512:i * 512 + 512]])
    fat = struct.unpack('<%dH' % (n + 2), f1[:2 * n + 4]); own = {}; files = dirs = 0; found = {}
    def chain(c, name):
        r = []
        while 2 <= c < n + 2:
            if c in own: bad.append('%s: cluster %d also belongs to %s' % (name, c, own[c])); break
            own[c] = name; r.append(c); c = fat[c]
        if r and c < 0xfff8: bad.append('%s: chain ends in %04x' % (name, c))
        return r
    todo = [('', None)]
    while todo:
        path, cl = todo.pop(); dirs += 1; end = False
        for l in ([rs + i for i in range(nr // 16)] if cl is None else [ds + (c - 2) * spc + i for c in cl for i in range(spc)]):
            if end: break
            d = read(l, 1)
            for o in range(0, 512, 32):
                e = d[o:o + 32]
                if e[0] == 0: end = True; break
                if e[0] == 0xe5 or e[11] & 8 or e[0] == 0x2e: continue
                nm = path + '/' + (e[:8].decode('cp437').rstrip() + '.' + e[8:11].decode('cp437').rstrip()).rstrip('.')
                c, z = struct.unpack_from('<HI', e, 26); k = chain(c, nm)
                if e[11] & 16: todo.append((nm, k)); continue
                files += 1; found[nm] = (z, k)
                if len(k) != (z + spc * 512 - 1) // (spc * 512): bad.append('%s: %d bytes but %d clusters' % (nm, z, len(k)))
    lost = [c for c in range(2, n + 2) if fat[c] and c not in own and fat[c] != 0xfff7]
    if lost: bad.append('%d lost clusters: %s' % (len(lost), lost[:20]))
    print('%d files, %d folders, %d of %d clusters of %d bytes used: %s' % (files, dirs, len(own), n, spc * 512, 'NO ERRORS' if not bad else ''))
    for x in bad: print('  WRONG:', x)
    for nm in show:
        if nm[0] == '=': open(nm[1:], 'w').write(''.join('%s %d\n' % (k, v[0]) for k, v in sorted(found.items()))); continue	# =file: all names and lengths
        if nm.upper() not in found: print(nm, 'not there'); continue
        z, k = found[nm.upper()]; d = b''.join(read(ds + (c - 2) * spc, spc) for c in k)[:z]
        print('%s, %d bytes:' % (nm, z), d[:2000].decode('cp437') if len(d) < 4000 else 'sum %08x' % (sum(d) & 0xffffffff))
    return bad, found
if __name__ == '__main__':
    f = open(sys.argv[1], 'rb')
    def read(l, n): f.seek(l * 512); return f.read(n * 512)
    sys.exit(bool(check(read, sys.argv[2:])[0]))
