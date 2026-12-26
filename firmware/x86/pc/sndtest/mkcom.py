"""mkcom.py <out folder> : three little DOS programs for testing sound, bytes by hand. With `list' behind it: disassembled (capstone).
  TONE.COM   the speaker by timer channel 2, 440 Hz (count 2712), 1 s
  SB14.COM   Sound Blaster, 11111 Hz, 40 blocks of 256 bytes, each started by command 14h from the interrupt: a sine wave of 347 Hz
  BITS.COM   the speaker's data bit alone, turned over by the program (gate off): about 1 kHz, 0.5 s"""
import math, struct, sys
def asm(parts):					# (label:) bytes; a string in a list: 'name' = rel8 to a label, '>name' = its address (word)
    lab, pc = {}, 0x100
    for p in parts:
        if isinstance(p, str): lab[p] = pc; continue
        for b in p: pc += 1 if not isinstance(b, str) else 2 if b[0] == '>' else 1
    out, pc = b'', 0x100
    for p in parts:
        if isinstance(p, str): continue
        for b in p:
            if not isinstance(b, str): out += bytes([b])
            elif b[0] == '>': out += struct.pack('<H', lab[b[1:]])
            else: out += struct.pack('<b', lab[b] - (0x100 + len(out) + 1))
    return out
END = [0xb8, 0, 0x4c, 0xcd, 0x21]
def wait(n, l): return [[0xb9, n & 255, n >> 8], l, [0xe4, 0x61, 0x24, 0x10, 0x38, 0xe0, 0x74], [l], [0x88, 0xc4, 0xe2], [l]]	# n times 16 us
TONE = asm([[0xb0, 0xb6, 0xe6, 0x43, 0xb8, 2712 & 255, 2712 >> 8, 0xe6, 0x42, 0x88, 0xe0, 0xe6, 0x42, 0xe4, 0x61, 0x0c, 3, 0xe6, 0x61], *wait(62500, 'w'),
    [0xe4, 0x61, 0x24, 0xfc, 0xe6, 0x61], END])
BITS = asm([[0xe4, 0x61, 0x24, 0xfc, 0xe6, 0x61, 0xba, 1000 & 255, 1000 >> 8], 'n', [0x34, 2, 0xe6, 0x61, 0x88, 0xc3], *wait(31, 'w'), [0x88, 0xd8, 0x4a, 0x75], ['n'],
    [0x24, 0xfc, 0xe6, 0x61], END])
def build_sb():
    P = []
    def call(l): P.append([0xe8]); P.append(('rel16', l))
    def cmd(v): P.append([0xb0, v]); call('send')
    # data: the sine at DS+1000h rounded to a place that does not cross 64 K: segment 5000h, offset 0
    P += [[0xb8, 0x00, 0x50, 0x8e, 0xc0, 0x31, 0xff, 0xbe], '>sine', [0xb9, 0, 1, 0xfc, 0xf3, 0xa4]]	# es = 5000h; di = 0; si = sine; 256 bytes
    P += [[0xb8, 0x0d, 0x25, 0xba], '>isr', [0xcd, 0x21, 0xe4, 0x21, 0x24, 0xdf, 0xe6, 0x21]]		# INT 0Dh; IRQ 5 open
    P += [[0xba, 0x26, 2, 0xb0, 1, 0xee, 0xb9, 100, 0], 'd', [0xe2], 'd', [0x30, 0xc0, 0xee]]		# DSP reset
    P += [[0xba, 0x2e, 2], 'q', [0xec, 0xa8, 0x80, 0x74], 'q', [0xba, 0x2a, 2, 0xec, 0x3c, 0xaa, 0x75], 'out']
    cmd(0xd1); cmd(0x40); cmd(256 - 90)
    call('block'); P += [[0xb4, 0, 0xfb], 'm', [0xf4, 0x80, 0x3e], '>left', [0, 0x75], 'm']			# until left = 0
    cmd(0xd3); P += ['out', END]
    P += ['isr', [0x50, 0x52, 0xba, 0x2e, 2, 0xec, 0xfe, 0x0e], '>left', [0x74], 'last']; call('block')
    P += ['last', [0xb0, 0x20, 0xe6, 0x20, 0x5a, 0x58, 0xcf]]
    P += ['block', [0xb0, 5, 0xe6, 0x0a, 0xe6, 0x0c, 0xb0, 0x49, 0xe6, 0x0b, 0x30, 0xc0, 0xe6, 2, 0xe6, 2, 0xb0, 5, 0xe6, 0x83, 0xb0, 0xff, 0xe6, 3, 0x30, 0xc0, 0xe6, 3, 0xb0, 1, 0xe6, 0x0a]]
    cmd(0x14); cmd(0xff); cmd(0); P += [[0xc3]]
    P += ['send', [0x52, 0x50, 0xba, 0x2c, 2], 's', [0xec, 0xa8, 0x80, 0x75], 's', [0x58, 0xee, 0x5a, 0xc3]]
    P += ['left', [40], 'sine', [128 + round(100 * math.sin(2 * math.pi * 8 * i / 256)) for i in range(256)]]
    return P
def link(P):				# a string after a byte list whose last byte is a short jump is a target, elsewhere a label
    out, lab, fix = bytearray(), {}, []
    J = {0xe2, 0x74, 0x75, 0xeb}
    for i, p in enumerate(P):
        if isinstance(p, tuple): fix.append((len(out), 2, p[1])); out += b'\0\0'
        elif isinstance(p, str):
            if p[0] == '>': fix.append((len(out), 3, p[1:])); out += b'\0\0'
            elif i and isinstance(P[i - 1], list) and P[i - 1][-1] in J and P[i - 1] is not END: fix.append((len(out), 1, p)); out += b'\0'
            else: lab[p] = len(out)
        else: out += bytes(p)
    for a, k, l in fix:
        if k == 1: out[a:a + 1] = struct.pack('<b', lab[l] - a - 1)
        elif k == 2: out[a:a + 2] = struct.pack('<h', lab[l] - a - 2)
        else: out[a:a + 2] = struct.pack('<H', lab[l] + 0x100)
    return bytes(out)
F = {'TONE.COM': TONE, 'BITS.COM': BITS, 'SB14.COM': link(build_sb())}
if 'list' in sys.argv:
    import capstone
    for n, b in F.items():
        print(n)
        for i in capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16).disasm(b[:len(b) - (257 if n[0] == 'S' else 0)], 0x100): print('  %03x %s %s' % (i.address, i.mnemonic, i.op_str))
else:
    for n, b in F.items(): open(sys.argv[1] + '/' + n, 'wb').write(b)
