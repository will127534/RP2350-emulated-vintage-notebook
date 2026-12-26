"""mkboot.py <file>: a floppy whose boot sector does what refrec's "int10" command says: it waits for [600h], loads the
registers from 602h, calls int 10h, and stores the registers back. Bytes by hand; there is no assembler."""
import sys
c = bytes.fromhex(
    "31C0 8ED8 8EC0 8ED0 BC007C FB"                                       # segments 0, stack, sti
    "A00006 08C0 74F9"                                                    # wait for [600h]
    "A10206 8B1E0406 8B0E0606 8B160806 8B2E0C06 8B3E0A06 CD10"            # ax bx cx dx bp di, int 10h
    "50 31C0 8ED8 8EC0 58 A30206 891E0406 890E0606 89160806 31C0 A20006") # and back
c += bytes([0xEB, 256 - (len(c) + 2 - 12)])
b = bytearray(1474560); b[:len(c)] = c; b[510:512] = b"\x55\xaa"
open(sys.argv[1], "wb").write(b)
