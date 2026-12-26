#!/usr/bin/env python3
"""mkcom.py <out.com> [echo] : COMT.COM, a DOS test of COM1 with interrupts. `comt 1|3|c' = divisor (hex digit: c 9600, 3 38400, 1 115200).
It sends GO<CR>, takes 16,384 bytes in an interrupt routine (FIFO on, 14 bytes deep) into a ring, sends each one back (RTS holds the
modem off while the ring is nearly full), then prints
in hex: bytes, their sum (16 bits), interrupts, longest the ring was. With `echo': COME.COM for a modem that echoes (the real one): it makes 16,384 letters itself, at most 2,048 under way, compares each that comes
back, and prints bytes back, wrong ones, interrupts, clock ticks (18.2 a second) and leaves with a CR. Written as bytes with their assembler text; --list checks them (capstone)."""
import struct, sys
code = bytearray(); lab = {}; fix = []
def b(h): code.extend(bytes.fromhex(h))
def L(n): lab[n] = len(code)
def j(op, n): b(op); fix.append((len(code), n, 1)); code.append(0)		# short jump
def w(op, n): b(op); fix.append((len(code), n, 2)); code.extend(b'\0\0')	# call near
def a(op, n): b(op); fix.append((len(code), n, 3)); code.extend(b'\0\0')	# address
VAR = 0x800					# variables behind the program, ring at 1000h, 4 KB
RXN, SUM, IRQ, HEAD, TAIL, MAX, OLD = (VAR + 2 * i for i in range(7))
v = lambda x: struct.pack('<H', x).hex()
b('fc a0 82 00')				# cld; mov al,[82h]   first letter behind the blank
b('2c 30 3c 0a'); j('72', 'dig'); b('24 df 2c 07')	# sub al,'0'; cmp al,10; jb dig; and al,0DFh; sub al,7
L('dig'); b('a2' + v(OLD + 4) + 'c6 06' + v(OLD + 5) + '00')	# mov [div],al; mov byte [off],0
b('31 c0 bf' + v(VAR) + 'b9 06 00 f3 ab')	# xor ax,ax; mov di,VAR; mov cx,6; rep stosw
b('b8 0c 35 cd 21 89 1e' + v(OLD) + '8c 06' + v(OLD + 2))	# mov ax,350Ch; int 21h; save it
a('ba', 'isr'); b('b8 0c 25 cd 21')		# mov dx,isr; mov ax,250Ch; int 21h
b('ba fb 03 b0 80 ee ba f8 03 a0' + v(OLD + 4) + 'ee 42 30 c0 ee')	# DLAB; divisor
b('ba fb 03 b0 03 ee 4a b0 c7 ee ba fc 03 b0 0b ee')	# LCR 8N1; FCR C7h; MCR 0Bh
b('ba f9 03 b0 01 ee e4 21 24 ef e6 21')	# IER 1; IRQ 4 open
if 'echo' not in sys.argv:
    a('be', 'go'); b('b9 03 00')			# mov si,go; mov cx,3
    L('g'); b('ac'); w('e8', 'put'); j('e2', 'g')	# lodsb; call put; loop g
    b('31 c9')					# xor cx,cx: sent back
    L('main'); b('8b 1e' + v(TAIL) + '3b 1e' + v(HEAD)); j('74', 'main')	# mov bx,[tail]; cmp bx,[head]; je main
    b('a1' + v(HEAD) + '29 d8 25 ff 0f 3b 06' + v(MAX)); j('76', 'nm'); b('a3' + v(MAX))	# deepest
    L('nm'); b('8a 1e' + v(OLD + 5) + '84 db'); j('75', 'off')	# mov bl,[off]; test bl,bl; jnz off   (AX = how full, more or less)
    b('3d 00 0c'); j('72', 'ok'); b('b0 09'); j('eb', 'rts')	# cmp ax,0C00h; jb ok; mov al,9: RTS away, the modem waits
    L('off'); b('3d 00 04'); j('73', 'ok'); b('b0 0b')	# cmp ax,400h; jae ok; mov al,0Bh: RTS back
    L('rts'); b('80 36' + v(OLD + 5) + '01 ba fc 03 ee')	# xor byte [off],1; out 3FCh
    L('ok'); b('8b 1e' + v(TAIL) + '8a 87 00 10 43 81 e3 ff 0f 89 1e' + v(TAIL))	# mov al,[bx+1000h]; inc bx; and bx,0FFFh; mov [tail],bx
    b('30 e4 01 06' + v(SUM)); w('e8', 'put')	# xor ah,ah; add [sum],ax; call put
    b('41 81 f9 00 40'); j('75', 'main')		# inc cx; cmp cx,4000h; jne main
else:
    T0 = OLD + 6
    b('06 31 c0 8e c0 26 a1 6c 04 a3' + v(T0) + '07 31 c9 31 ed')	# start = [0:46Ch]; cx sent, bp back
    L('main'); b('81 f9 00 40'); j('74', 'rcv'); b('89 c8 29 e8 3d 00 08'); j('73', 'rcv')	# all sent, or 2048 under way
    b('ba fd 03 ec a8 20'); j('74', 'rcv'); b('89 c8'); w('e8', 'gen'); b('ba f8 03 ee 41')	# room: next one
    L('rcv'); b('8b 1e' + v(TAIL) + '3b 1e' + v(HEAD)); j('74', 'idle')
    b('8a 97 00 10 43 81 e3 ff 0f 89 1e' + v(TAIL) + '89 e8'); w('e8', 'gen')	# dl = the byte; al = what it should be
    b('45 38 d0'); j('74', 'idle'); b('ff 06' + v(SUM))		# inc bp; cmp al,dl; je; inc [wrong]
    L('idle'); b('81 fd 00 40'); j('75', 'main')
    b('06 31 c0 8e c0 26 a1 6c 04 07 2b 06' + v(T0) + 'a3' + v(MAX))
    b('b0 0d'); w('e8', 'put')
b('ba f9 03 30 c0 ee e4 21 0c 10 e6 21')	# IER 0; IRQ 4 shut
b('be' + v(VAR) + 'b9 03 00')			# mov si,VAR; mov cx,3
L('p'); b('ad'); w('e8', 'hex'); j('e2', 'p'); b('a1' + v(MAX)); w('e8', 'hex')
b('1e c5 16' + v(OLD) + 'b8 0c 25 cd 21 1f b8 00 4c cd 21')	# push ds; lds dx,[old]; int 21h/250Ch; pop ds; exit
L('put'); b('50 ba fd 03')			# push ax; mov dx,3FDh
L('pw'); b('ec a8 20'); j('74', 'pw'); b('58 ba f8 03 ee c3')	# in al,dx; test al,20h; jz pw; pop ax; out 3F8h; ret
L('gen'); b('30 e0 24 3f 04 20 c3')		# xor al,ah; and al,3Fh; add al,20h; ret
L('hex'); b('51 b9 04 00')			# push cx; mov cx,4
L('h'); b('c1 c0 04 50 24 0f 04 90 27 14 40 27 b4 0e cd 10 58'); j('e2', 'h')	# rol ax,4; push; and al,15; add 90h; daa; adc 40h; daa; int 10h/0Eh; pop
b('50 b8 20 0e cd 10 58 59 c3')			# a blank; ret
L('isr'); b('50 53 52 1e 0e 1f ff 06' + v(IRQ))	# push ax,bx,dx,ds; push cs; pop ds; inc [irq]
L('i'); b('ba fa 03 ec a8 01'); j('75', 'done')	# in al,IIR; test al,1; jnz done
L('r'); b('ba fd 03 ec a8 01'); j('74', 'i')	# LSR; no more: back to IIR
b('ba f8 03 ec 8b 1e' + v(HEAD) + '88 87 00 10 43 81 e3 ff 0f 89 1e' + v(HEAD) + 'ff 06' + v(RXN)); j('eb', 'r')
L('done'); b('b0 20 e6 20 1f 5a 5b 58 cf')	# EOI; pop; iret
L('go'); code.extend(b'GO\r')
for at, n, k in fix:
    if k == 1:
        d = lab[n] - at - 1; assert -128 <= d < 128, n; code[at] = d & 255
    else: struct.pack_into('<H', code, at, (lab[n] - at - 2 if k == 2 else lab[n] + 0x100) & 0xffff)
if sys.argv[1] == '--list':
    import capstone
    for i in capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16).disasm(bytes(code), 0x100): print('%04x %-14s %s %s' % (i.address, i.bytes.hex(), i.mnemonic, i.op_str))
else: open(sys.argv[1], 'wb').write(code)
