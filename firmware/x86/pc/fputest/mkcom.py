#!/usr/bin/env python3
"""mkcom.py <folder> : two DOS programs that use the 80387, as bytes with their assembler text (no assembler anywhere); --list checks them (capstone).
FT.COM       INT 11h, CMOS 14h, CW and SW after FNINIT; ten values x 10^15 by FBSTP; then 1/0 unmasked: how often the BIOS's INT 2 came, status word there
FL.COM <1-9> runs until a key is pressed: again and again the sum of 1 / (k (k + n)), k = 1 to 3000, with five other numbers (n and four more) lying on the FPU stack
             all the time. Prints rounds, rounds that gave something else (or found the five numbers changed), and the sum's ten bytes."""
import struct, sys
code = lab = fix = None
def new():
    global code, lab, fix
    code = bytearray(); lab = {}; fix = []
def b(h): code.extend(bytes.fromhex(h))
def L(n): lab[n] = len(code)
def j(op, n): b(op); fix.append((len(code), n, 1)); code.append(0)		# short jump
def w(op, n): b(op); fix.append((len(code), n, 2)); code.extend(b'\0\0')	# near call or jump
def a(op, n, tail=''): b(op); fix.append((len(code), n, 3)); code.extend(b'\0\0'); b(tail)	# address
def done(fn):
    for at, n, k in fix:
        d = lab[n]
        if k == 1:
            assert -128 <= d - at - 1 < 128, n
            code[at] = d - at - 1 & 255
        else: struct.pack_into('<H', code, at, (d - at - 2 if k == 2 else d + 0x100) & 0xffff)
    open(fn, 'wb').write(code)
    if '--list' in sys.argv:
        from capstone import Cs, CS_ARCH_X86, CS_MODE_16
        for i in Cs(CS_ARCH_X86, CS_MODE_16).disasm(bytes(code[:lab['data']]), 0x100): print('%04x %-14s %s %s' % (i.address, i.bytes.hex(), i.mnemonic, i.op_str))
def printers():
    L('hex16'); b('88 c3 88 e0'); w('e8', 'hex8'); b('88 d8')		# mov bl,al; mov al,ah; call hex8; mov al,bl
    L('hex8'); b('50 c0 e8 04'); w('e8', 'dig'); b('58')			# push ax; shr al,4; call dig; pop ax
    L('dig'); b('24 0f 04 90 27 14 40 27')				# and al,15; add al,90h; daa; adc al,40h; daa
    L('chr'); b('50 52 88 c2 b4 02 cd 21 5a 58 c3')			# push ax,dx; mov dl,al; mov ah,2; int 21h; pop
    L('nl'); b('b0 0d'); w('e8', 'chr'); b('b0 0a'); j('eb', 'chr')

def ft():
    new()
    b('fc cd 11'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr')		# cld; int 11h
    b('b0 14 e6 70 e4 71'); w('e8', 'hex8'); b('b0 20'); w('e8', 'chr')	# CMOS 14h
    a('c7 06', 'cw', '5a 5a'); a('c7 06', 'sw', '5a 5a'); b('db e3'); a('d9 3e', 'cw'); a('dd 3e', 'sw')	# fninit; fnstcw; fnstsw
    a('a1', 'cw'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr'); a('a1', 'sw'); w('e8', 'hex16'); w('e8', 'nl')
    vals = [('pi', lambda: b('d9 eb')), ('sqrt 2', lambda: b('d9 e8 d9 e8 de c1 d9 fa')), ('sin 1', lambda: b('d9 e8 d9 fe')), ('cos 1', lambda: b('d9 e8 d9 ff')),
        ('tan 1', lambda: b('d9 e8 d9 f2 dd d8')), ('atan 1/2', lambda: (b('d9 e8'), a('df 06', 'two'), b('d9 f3'))), ('ln 10', lambda: (b('d9 ed'), a('df 06', 'ten'), b('d9 f1'))),
        ('2^.5-1', lambda: (b('d9 e8'), a('de 36', 'two'), b('d9 f0'))), ('1/3', lambda: (b('d9 e8'), a('de 36', 'three'))), ('-log2 10', lambda: b('d9 e9 d9 e0'))]
    for n, f in vals:
        f(); a('df 2e', 'scale'); b('de c9'); a('df 36', 'bcd'); b('9b')	# fild qword scale; fmulp; fbstp bcd; fwait
        a('be', 'n' + n); w('e8', 'val')
    # an unmasked 1/0: the FPU's error -> IRQ 13 -> INT 75h -> INT 2
    b('b8 02 35 cd 21'); a('89 1e', 'old'); a('8c 06', 'old2')		# mov ax,3502h; int 21h
    a('ba', 'int2'); b('b8 02 25 cd 21'); b('db e3'); a('d9 2e', 'cwz')	# set INT 2; fninit; fldcw 037Bh
    b('d9 e8 d9 ee de f9 9b d9 e8 9b')					# fld1; fldz; fdivp; fwait; fld1; fwait
    a('a1', 'cnt'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr'); a('a1', 'swi'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr')
    a('dd 3e', 'sw'); a('a1', 'sw'); w('e8', 'hex16'); w('e8', 'nl')
    b('db e3 1e'); a('c5 16', 'old'); b('b8 02 25 cd 21 1f b8 00 4c cd 21')
    L('int2'); b('50 1e 0e 1f'); a('ff 06', 'cnt'); a('dd 3e', 'swi'); b('db e2 1f 58 cf')	# push ax,ds; push cs; pop ds; inc cnt; fnstsw; fnclex; iret
    L('val'); b('ac 84 c0'); j('74', 'v1'); w('e8', 'chr'); j('eb', 'val')	# name
    L('v1'); b('b0 20'); w('e8', 'chr'); a('be', 'bcd'); b('83 c6 09 b0 2b f6 04 80'); j('74', 'v2'); b('b0 2d')
    L('v2'); w('e8', 'chr'); b('4e b9 09 00 fd')				# dec si; mov cx,9; std
    L('v3'); b('ac'); w('e8', 'hex8'); j('e2', 'v3'); b('fc'); w('e9', 'nl')
    printers()
    L('data')
    L('cw'); b('0000'); L('sw'); b('0000'); L('swi'); b('0000'); L('cnt'); b('0000'); L('old'); b('0000'); L('old2'); b('0000'); L('cwz'); b('7b03')
    L('two'); b('0200'); L('three'); b('0300'); L('ten'); b('0a00'); L('scale'); code.extend(struct.pack('<q', 10 ** 15)); L('bcd'); code.extend(bytes(10))
    for n, f in vals: L('n' + n); code.extend(n.ljust(9).encode() + b'\0')
    done(sys.argv[1] + '/FT.COM')

def fl():
    new()
    b('fc a0 82 00 24 0f 30 e4'); a('a3', 'n')				# al = [82h] & 15; mov [n],ax
    for i in range(1, 5): b('05 e8 03'); a('a3', 'c%d' % i)		# add ax,1000; mov [ci],ax
    L('round'); b('db e3'); a('df 06', 'n')
    for i in range(1, 5): a('df 06', 'c%d' % i)
    b('d9 ee b9 b8 0b'); a('c7 06', 'k', '01 00')			# fldz; mov cx,3000; mov [k],1
    L('sum'); a('df 06', 'k'); a('df 06', 'k'); a('de 06', 'n'); b('de c9 d9 e8 de f1 de c1'); a('ff 06', 'k'); j('e2', 'sum')
    a('db 3e', 'res'); b('31 d2')						# fstp tbyte res; xor dx,dx
    for i in range(4, 0, -1): a('de 1e', 'c%d' % i); b('9b df e0 80 e4 45 80 fc 40'); j('74', 'e%d' % i); b('42'); L('e%d' % i)	# ficomp; fstsw ax; and ah,45h; cmp ah,40h
    a('de 1e', 'n'); b('9b df e0 80 e4 45 80 fc 40'); j('74', 'e0'); b('42'); L('e0')
    a('ff 06', 'rounds'); b('1e 07'); a('be', 'res'); a('bf', 'ref'); b('b9 05 00')
    a('83 3e', 'rounds', '01'); j('75', 'cmp'); b('f3 a5'); j('eb', 'cmpd')	# the first round's result is the measure
    L('cmp'); b('f3 a7'); j('74', 'cmpd'); b('42')
    L('cmpd'); b('85 d2'); j('74', 'good'); a('ff 06', 'bad')
    L('good'); b('b0 0d'); w('e8', 'chr'); a('a1', 'rounds'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr'); a('a1', 'bad'); w('e8', 'hex16'); b('b0 20'); w('e8', 'chr')
    a('be', 'res'); b('83 c6 09 b9 0a 00 fd'); L('p'); b('ac'); w('e8', 'hex8'); j('e2', 'p'); b('fc')
    b('b4 0b cd 21 84 c0'); j('75', 'end'); w('e9', 'round')
    L('end'); b('b4 07 cd 21'); w('e8', 'nl'); b('db e3 b8 00 4c cd 21')
    printers()
    L('data')
    for n in ('n', 'c1', 'c2', 'c3', 'c4', 'c5', 'k', 'rounds', 'bad'): L(n); b('0000')
    L('res'); code.extend(bytes(10)); L('ref'); code.extend(bytes(10))
    done(sys.argv[1] + '/FL.COM')
ft(); fl()
