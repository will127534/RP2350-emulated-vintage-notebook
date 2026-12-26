#!/usr/bin/env python3
"""make_msdos.py <folder> <hard disk.img> <MB> | make_msdos.py <folder> floppy <floppy.img> : bootable MS-DOS 6.22 disks from your own installation disks

<folder> holds Disk1.img, Disk2.img and Disk3.img, 1.44 MB each. They are only read. No file of MS-DOS is in this repository.
  hard disk   one FAT16 partition: MS-DOS's boot sector around the disk's own parameter block (what SYS C: writes), IO.SYS and MSDOS.SYS first and in one
              piece, COMMAND.COM, everything of the three disks unpacked in C:\\DOS, C:\\TEMP, CONFIG.SYS and AUTOEXEC.BAT. 24 MB fit into the notebook's flash
  floppy      1.44 MB with the system, HIMEM.SYS and the programs in TOOLS
MS-DOS believes the parameter block only if the maker's name in the boot sector is MSDOS5.0."""
import os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [HERE, os.path.join(HERE, '../windrv')]
import fat16, winiso
S = 512; TIME = (6 << 11 | 22 << 5, 14 << 9 | 5 << 5 | 31)		# 6:22 on 31 May 1994, on every file of it
SKIP = 'SETUP.EXE SETUP.MSG DOSSETUP.INI PACKING.LST CONFIG.SYS AUTOEXEC.BAT'.split()		# SETUP's own things
EXT = dict(CO_='COM', EX_='EXE', SY_='SYS', HL_='HLP', TX_='TXT', CP_='CPI', DL_='DLL', IN_='INF', PR_='PRO', OV_='OVL', LS_='LST', GR_='GRP', BA_='BAS', VI_='VID') | {'38_': '386'}
TOOLS = 'MEM.EXE SYS.COM FORMAT.COM FDISK.EXE EDIT.COM QBASIC.EXE ATTRIB.EXE CHKDSK.EXE XCOPY.EXE DEBUG.EXE MORE.COM HIMEM.SYS'.split()
HD = {'CONFIG.SYS': ['DEVICE=C:\\DOS\\HIMEM.SYS /TESTMEM:OFF', 'DOS=HIGH', 'FILES=40', 'BUFFERS=20', 'STACKS=9,256', 'LASTDRIVE=E', 'SHELL=C:\\DOS\\COMMAND.COM C:\\DOS\\ /E:1024 /P'],
      'AUTOEXEC.BAT': ['@ECHO OFF', 'PATH C:\\DOS;C:\\WINDOWS;C:\\', 'PROMPT $P$G', 'SET TEMP=C:\\TEMP', 'C:\\DOS\\DOSKEY', 'VER']}
FD = {'CONFIG.SYS': ['DEVICE=HIMEM.SYS /TESTMEM:OFF', 'DOS=HIGH', 'FILES=30', 'BUFFERS=20'], 'AUTOEXEC.BAT': ['@ECHO OFF', 'PROMPT $P$G', 'VER']}
def name(e): return (e[:8].decode('cp437').rstrip() + '.' + e[8:11].decode('cp437').rstrip()).rstrip('.')
def text(lines): return ('\r\n'.join(lines) + '\r\n').encode()
def entry(nm, attr, cl, size): return struct.pack('<11sB10xHHHI', fat16.n83(nm), attr, *TIME, cl, size)

def source(folder):
    files = {}; boot = None
    for i in 1, 2, 3:
        f = fat16.Fat(os.path.join(folder, 'Disk%d.img' % i), 0)
        if i == 1: boot = f.rd(0)
        for _, _, e in f.ents(0):
            n = name(e)
            if e[11] & 24 or n in SKIP: continue
            d = f.get(n); b, _, x = n.partition('.')
            if x.endswith('_'): d = winiso.unpack(d); n = b + '.' + EXT[x]
            assert n not in files, n
            files[n] = d
    if boot[3:11] != b'MSDOS5.0' or b'IO      SYSMSDOS   SYS' not in boot or not {'IO.SYS', 'MSDOS.SYS', 'COMMAND.COM', 'HIMEM.SYS'} <= set(files): sys.exit('not the installation disks of MS-DOS 6.22')
    return boot, files

def harddisk(folder, out, mb):
    boot, files = source(folder); fat16.new(out, mb); f = fat16.Fat(out)
    def put(d, n, data, attr=0x20):
        c = f.dir(d); cs = f.spc * S; r = f.alloc((len(data) + cs - 1) // cs)		# a new disk: always in one piece
        for i, k in enumerate(r): f.wr(f.ds + (k - 2) * f.spc, data[i * cs:i * cs + cs].ljust(cs, b'\0'))
        f.add(c, entry(n, attr, r[0], len(data))); return r
    root = b''.join(f.rd(l) for l in f.secs(0)); label = root[:32]
    f.wr(f.rs, bytes(32))							# the label goes behind the system: IO.SYS must be the first entry
    assert put('', 'IO.SYS', files['IO.SYS'], 7)[0] == 2
    put('', 'MSDOS.SYS', files['MSDOS.SYS'], 7); f.add(0, label); put('', 'COMMAND.COM', files['COMMAND.COM'])
    for n in HD: put('', n, text(HD[n]))
    f.mkdir('DOS'); f.mkdir('TEMP')
    for n in sorted(files):
        if n not in ('IO.SYS', 'MSDOS.SYS'): put('DOS', n, files[n])
    b = f.rd(f.off); f.wr(f.off, boot[:11] + b[11:62] + boot[62:]); f.flush(); f.f.close()
    f = fat16.Fat(out)								# read back
    for n, d in files.items(): assert f.get(n if n in ('IO.SYS', 'MSDOS.SYS') else 'DOS/' + n) == d, n
    print('%s: MS-DOS 6.22, %d files, %.1f of %d MB used' % (out, len(files), sum(1 for x in f.fat[2:] if x) * f.spc * S / 1e6, mb))

def floppy(folder, out):
    boot, files = source(folder); spc, res, nf, nr, ts, _, spf = struct.unpack_from('<BHBHHBH', boot, 13)
    assert (spc, nf, nr, ts, spf) == (1, 2, 224, 2880, 9), 'Disk1.img is not a 1.44 MB disk'
    img = bytearray(ts * S); img[:S] = boot; fat = [0xff0, 0xfff]; root = b''; data = res + nf * spf + nr // 16
    todo = [('IO.SYS', files['IO.SYS'], 7), ('MSDOS.SYS', files['MSDOS.SYS'], 7), ('COMMAND.COM', files['COMMAND.COM'], 32)]
    todo += [(n, text(FD[n]), 32) for n in FD] + [(n, files[n], 32) for n in TOOLS]
    for n, d, a in todo:
        c = len(fat); k = (len(d) + S - 1) // S; at = (data + c - 2) * S
        assert at + len(d) <= len(img), 'the floppy is full'
        img[at:at + len(d)] = d; fat += [*range(c + 1, c + k), 0xfff]; root += entry(n, a, c, len(d))
    fat += [0] * (len(fat) & 1)
    t = b''.join(struct.pack('<I', a | b << 12)[:3] for a, b in zip(fat[::2], fat[1::2])).ljust(spf * S, b'\0')
    for i in range(nf): img[(res + i * spf) * S:(res + (i + 1) * spf) * S] = t
    o = (res + nf * spf) * S; img[o:o + len(root)] = root
    open(out, 'wb').write(img); f = fat16.Fat(out, 0)
    for n, d, _ in todo: assert f.get(n) == d, n
    print(out + ': MS-DOS 6.22 floppy,', len(todo), 'files')

if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) != 3: sys.exit(__doc__)
    floppy(a[0], a[2]) if a[1] == 'floppy' else harddisk(a[0], a[1], int(a[2]))
