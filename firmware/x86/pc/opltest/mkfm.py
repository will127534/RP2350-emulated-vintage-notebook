"""mkfm.py <out folder> : FMSCALE.COM, bytes by hand (the assembler of ../sndtest/mkcom.py): looks for an AdLib card as games do (timer 1, waiting by reading the status), says
what it found, and plays C major up from middle C, each note 0.3 s by the refresh bit of port 61h, on one channel, then a chord of three; ends. FMSCALE 2 at the prompt: through
the Sound Blaster's ports 228h, 229h."""
import struct, sys
P = []
def a(*b): P.append(list(b))
def call(l): P.append([0xe8]); P.append(('rel16', l))
def reg(r, v): a(0xb8, v, r); call('out')			# mov ax, r << 8 | v
def link(P):
    out, lab, fix = bytearray(), {}, []; J = {0xe2, 0x74, 0x75, 0xeb}
    for i, p in enumerate(P):
        if isinstance(p, tuple): fix.append((len(out), 2, p[1])); out += b'\0\0'
        elif isinstance(p, str):
            if p[0] == '>': fix.append((len(out), 3, p[1:])); out += b'\0\0'
            elif isinstance(P[i - 1], list) and P[i - 1] and P[i - 1][-1] in J: fix.append((len(out), 1, p)); out += b'\0'
            else: lab[p] = len(out)
        else: out += bytes(p)
    for x, k, l in fix:
        if k == 1: out[x:x + 1] = struct.pack('<b', lab[l] - x - 1)
        elif k == 2: out[x:x + 2] = struct.pack('<h', lab[l] - x - 2)
        else: out[x:x + 2] = struct.pack('<H', lab[l] + 0x100)
    return bytes(out)
a(0xbd, 0x88, 0x03)							# mov bp, 388h
a(0x80, 0x3e, 0x82, 0, 0x32, 0x75); P.append('p1'); a(0xbd, 0x28, 0x02); P.append('p1')		# command line " 2": 228h
reg(4, 0x60); reg(4, 0x80); a(0x89, 0xea, 0xec, 0x88, 0xc3)		# mov dx, bp / in al, dx / mov bl, al
reg(2, 0xff); reg(4, 0x21); a(0x89, 0xea, 0xb9, 200, 0); P.append('w1'); a(0xec, 0xe2); P.append('w1'); a(0x88, 0xc7)	# 200 reads; mov bh, al
reg(4, 0x60); reg(4, 0x80)
a(0x81, 0xe3, 0xe0, 0xe0, 0x81, 0xfb, 0x00, 0xc0, 0xba); P.append('>yes'); a(0x74); P.append('ok'); a(0xba); P.append('>no'); a(0xb4, 9, 0xcd, 0x21, 0xb8, 1, 0x4c, 0xcd, 0x21)
P.append('ok'); a(0xb4, 9, 0xcd, 0x21)
reg(1, 0x20)
for c in range(3):
    for r, v in ((0x20, 0x01), (0x40, 0x18), (0x60, 0xf4), (0x80, 0x55), (0x23, 0x01), (0x43, 0x04), (0x63, 0xf3), (0x83, 0x55)): reg(r + c, v)
    reg(0xc0 + c, 0x06)
F = [round(f * 2 ** 16 / 49716) for f in (261.63, 293.66, 329.63, 349.23, 392.0, 440.0, 493.88, 523.25)]		# block 4
def note(c, f, on): reg(0xa0 + c, f & 255); reg(0xb0 + c, (0x20 if on else 0) | 4 << 2 | f >> 8)
def wait(ms): a(0xb9, *struct.pack('<H', int(ms * 1000 / 15.085))); call('wait')
for f in F: note(0, f, 1); wait(250); reg(0xb0, 0x10 | f >> 8); wait(50)
for c, i in ((0, 0), (1, 2), (2, 4)): note(c, F[i], 1)
wait(900)
for c, i in ((0, 0), (1, 2), (2, 4)): reg(0xb0 + c, 0x10 | F[i] >> 8)
wait(300); a(0xb8, 0, 0x4c, 0xcd, 0x21)
P.append('out'); a(0x89, 0xea, 0x86, 0xc4, 0xee, 0xb9, 6, 0); P.append('d1'); a(0xec, 0xe2); P.append('d1'); a(0x42, 0x86, 0xc4, 0xee, 0x4a, 0xb9, 35, 0); P.append('d2'); a(0xec, 0xe2); P.append('d2'); a(0xc3)	# as the AdLib manual: 6 and 35 reads
P.append('wait'); a(0xe4, 0x61, 0x24, 0x10, 0x38, 0xe0, 0x74); P.append('wait'); a(0x88, 0xc4, 0xe2); P.append('wait'); a(0xc3)
P.append('yes'); P.append(list(b'AdLib card found\r\n$')); P.append('no'); P.append(list(b'No AdLib card\r\n$'))
b = link(P)
if 'list' in sys.argv:
    import capstone
    for i in capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16).disasm(b, 0x100): print('  %03x %s %s' % (i.address, i.mnemonic, i.op_str))
else: open(sys.argv[1] + '/FMSCALE.COM', 'wb').write(b)
