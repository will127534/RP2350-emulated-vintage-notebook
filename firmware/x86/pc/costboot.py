"""costboot.py <out.img> : a floppy whose boot sector measures the BIOS alone (no DOS): marks at 0000:04F0
1 start, 2 after 2000 reads of 1 sector of the hard disk, 3 after 2000 of 8, 4 after 200 of 127, 5 after 2000 of 1 sector of
the floppy, 6 after 20000 INT 16h/01h, 7 after 20000 INT 1Ah/00h, 8 after 20000 rounds of the empty loop (to subtract)."""
import sys, struct
c = bytearray(b"\xfa\x31\xc0\x8e\xd8\x8e\xd0\xbc\x00\x7c\xfb\xfc")		# cli; xor ax,ax; ds, ss = 0; sp = 7C00; sti; cld
mark = lambda n: b"\xc6\x06\xf0\x04" + bytes([n])			# mov byte [4F0h],n
def loop(n, body):
    s = b"\xbe" + struct.pack("<H", n)				# mov si,n
    b = body + b"\x4e"						# ...; dec si
    return s + b + b"\x75" + struct.pack("b", -(len(b) + 2))	# jnz
def rd(count, drive): return b"\xb8" + bytes([count, 2]) + b"\xb9\x01\x00\xba" + bytes([drive, 0]) + b"\xcd\x13"	# mov ax,02nn; cx=1; dx; int 13h
c += b"\xb8\x00\x10\x8e\xc0\x31\xdb"					# es:bx = 1000:0000
c += mark(1) + loop(2000, rd(1, 0x80)) + mark(2) + loop(2000, rd(8, 0x80)) + mark(3) + loop(200, rd(127, 0x80)) + mark(4)
c += loop(2000, rd(1, 0)) + mark(5) + loop(20000, b"\xb4\x01\xcd\x16") + mark(6) + loop(20000, b"\xb4\x00\xcd\x1a") + mark(7)
c += loop(20000, b"\xb4\x00\x90") + mark(8) + b"\xf4\xeb\xfd"
c = bytes(c).ljust(510, b"\0") + b"\x55\xaa"
open(sys.argv[1], "wb").write(c.ljust(1474560, b"\0"))
