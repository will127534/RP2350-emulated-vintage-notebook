"""biostest.py img <out.img>        : a floppy that makes a list of BIOS calls and keeps all registers after each
biostest.py run <port>              : waits for the end on a running pcbench or refcost and prints the results as text
Run it on both and diff: SeaBIOS is the second opinion on what a BIOS call returns."""
import sys, struct, socket
CALLS = []		# name, int, ax, bx, cx, dx, si, di, es
def c(name, i, ax=0, bx=0, cx=0, dx=0, si=0, di=0, es=0): CALLS.append((name, i, ax, bx, cx, dx, si, di, es))
DAP, GDT, BUF, PRM, E8 = 0xA200, 0xA300, 0xB000, 0xA400, 0xA500
c("equipment", 0x11); c("memory", 0x12)
for d in (0, 1, 0x80, 0x81):
    c("disk reset %02x" % d, 0x13, 0, dx=d); c("disk status", 0x13, 0x100, dx=d)
    c("disk params", 0x13, 0x800, dx=d); c("disk type", 0x13, 0x1500, dx=d)
    c("disk read 1", 0x13, 0x201, BUF, 1, d); c("disk verify 5", 0x13, 0x405, BUF, 1, d)
    c("sector 0", 0x13, 0x201, BUF, 0, d); c("head 200", 0x13, 0x201, BUF, 1, d | 200 << 8); c("cylinder 1000", 0x13, 0x201, BUF, 0xE8C1, d)
    c("0 sectors", 0x13, 0x200, BUF, 1, d); c("ext check", 0x13, 0x4100, 0x55AA, 0, d); c("function 77", 0x13, 0x7700, 0, 0, d)
c("change line 0", 0x13, 0x1600); c("seek 80", 0x13, 0xC00, 0, 1, 0x80); c("ready 80", 0x13, 0x1000, dx=0x80); c("recal 80", 0x13, 0x1100, dx=0x80)
c("ext read", 0x13, 0x4200, dx=0x80, si=DAP); c("ext verify", 0x13, 0x4400, dx=0x80, si=DAP); c("ext params", 0x13, 0x4800, dx=0x80, si=PRM)
c("ext read beyond", 0x13, 0x4200, dx=0x80, si=DAP + 16)
c("com init", 0x14, 0xE3); c("com status", 0x14, 0x300); c("lpt status", 0x17, 0x200)
for a in (0x2402, 0x2400, 0x2402, 0x2401, 0x2402, 0x2403): c("A20 %04x" % a, 0x15, a)
c("key intercept", 0x15, 0x4F1E); c("APM", 0x15, 0x5300); c("open", 0x15, 0x8000); c("joystick", 0x15, 0x8400); c("sysreq", 0x15, 0x8500)
c("wait 1 ms", 0x15, 0x8600, cx=0, dx=1000); c("wait 100 ms", 0x15, 0x8600, cx=1, dx=0x86A0); c("block move", 0x15, 0x8700, cx=16, si=GDT)
c("ext mem", 0x15, 0x8800); c("busy", 0x15, 0x9000); c("post", 0x15, 0x9100); c("config", 0x15, 0xC000); c("EBDA", 0x15, 0xC100)
c("E801", 0x15, 0xE801); c("function 77", 0x15, 0x7700)
c("mouse init", 0x15, 0xC205, 0x300); c("mouse reset", 0x15, 0xC201); c("mouse id", 0x15, 0xC204); c("mouse rate", 0x15, 0xC202, 0x500)
c("mouse res", 0x15, 0xC203, 0x300); c("mouse status", 0x15, 0xC206, 0); c("mouse handler", 0x15, 0xC207, 0x7D00); c("mouse on", 0x15, 0xC200, 0x100)
c("mouse status", 0x15, 0xC206, 0); c("mouse off", 0x15, 0xC200, 0); c("mouse bad", 0x15, 0xC20F)
c("key? none", 0x16, 0x100); c("shift flags", 0x16, 0x200); c("shift flags 12", 0x16, 0x1200)
c("push 1E61", 0x16, 0x500, cx=0x1E61); c("push E0 key", 0x16, 0x500, cx=0x48E0); c("push F11", 0x16, 0x500, cx=0x8500); c("push E00D", 0x16, 0x500, cx=0xE00D)
c("key? 1", 0x16, 0x100); c("key 0", 0x16, 0); c("key? 1", 0x16, 0x100); c("key 0 E0", 0x16, 0); c("key? 11", 0x16, 0x1100); c("key 10", 0x16, 0x1000); c("key 0 enter", 0x16, 0)
c("key? none", 0x16, 0x1100); c("push 48E0", 0x16, 0x500, cx=0x48E0); c("key 10 E0", 0x16, 0x1000); c("function 9", 0x16, 0x900)
c("set ticks", 0x1A, 0x100, cx=0x12, dx=0x3456); c("get ticks", 0x1A, 0); c("time", 0x1A, 0x200); c("date", 0x1A, 0x400); c("PCI", 0x1A, 0xB101); c("function 77", 0x1A, 0x7700)
E820 = 6		# E820h needs 32-bit registers: made by a piece of code of its own

def image(fn):
    b = bytearray(b"\xfa\x31\xc0\x8e\xd8\x8e\xd0\x8e\xc0\xbc\x00\x7c\xfb\xfc")
    b += b"\xb8\x11\x02\xbb\x00\x7e\xb9\x02\x00\xba\x00\x00\xcd\x13"		# ax=0211 bx=7E00 cx=2 dx=0 int 13h: 17 sectors to 7E00h..9FFFh
    b += b"\xc7\x06\xf2\x04\x00\x80"			# mov word [4F2h],8000h
    L = len(b)
    b += b"\x8b\x2e\xf2\x04\x8a\x46\x00\x84\xc0"	# mov bp,[4F2h]; mov al,[bp]; test al,al
    jz = len(b); b += b"\x74\x00"
    at = len(b) + 1; b += b"\xa2\x00\x00"		# mov [the int number],al
    b += b"\x8b\x46\x0e\x8e\xc0\x8b\x5e\x04\x8b\x4e\x06\x8b\x56\x08\x8b\x76\x0a\x8b\x7e\x0c\x8b\x46\x02"
    struct.pack_into("<H", b, at, 0x7C00 + len(b) + 1); b += b"\xcd\x00"
    b += b"\x9c\x8b\x2e\xf2\x04\x89\x86\x00\x40\x89\x9e\x02\x40\x89\x8e\x04\x40\x89\x96\x06\x40\x89\xb6\x08\x40\x89\xbe\x0a\x40\x8c\xc0\x89\x86\x0c\x40\x58\x89\x86\x0e\x40"
    b += b"\x31\xc0\x8e\xd8\x83\x06\xf2\x04\x10"	# ds = 0; next
    b += b"\xeb" + struct.pack("b", L - len(b) - 2)
    b[jz + 1] = len(b) - jz - 2
    # E820: di = E8; ebx = 0; 6 times: eax=E820 edx=SMAP ecx=20 int 15; keep flags, ebx, and 20 bytes
    b += b"\x31\xff\x8e\xc7\xbf" + struct.pack("<H", E8) + b"\x66\x31\xdb\xbe" + struct.pack("<H", E820)
    M = len(b)
    b += b"\x66\xb8\x20\xe8\x00\x00\x66\xba\x50\x41\x4d\x53\x66\xb9\x14\x00\x00\x00\xcd\x15"
    b += b"\x66\x89\x5d\x14\x0f\x92\x45\x18\x83\xc7\x20\x4e"	# [di+20]=ebx; setc [di+24]; add di,32; dec si
    b += b"\x75" + struct.pack("b", M - len(b) - 2)
    b += b"\xc6\x06\xf0\x04\x09\xf4\xeb\xfd"
    assert len(b) < 510
    img = bytearray(bytes(b).ljust(510, b"\0") + b"\x55\xaa").ljust(1474560, b"\0")
    p = lambda a: 512 + a - 0x7E00				# where address a is in the image
    for i, (n, no, ax, bx, cx, dx, si, di, es) in enumerate(CALLS):
        struct.pack_into("<8H", img, p(0x8000 + 16 * i), no, ax, bx, cx, dx, si, di, es)
    # the parameter blocks lie behind the 17 sectors: copied there by one more read is simpler to avoid: put them below 9FFFh
    q = p(0x9A00)
    struct.pack_into("<BBHHHII", img, q, 16, 0, 2, 0xB400, 0, 0, 0)			# 2 sectors, LBA 0 to 0:B400
    struct.pack_into("<BBHHHII", img, q + 16, 16, 0, 2, 0xB400, 0, 0x7FFFFFF0, 0)
    g = p(0x9B00)
    struct.pack_into("<HHBBH", img, g + 16, 0xFFFF, 0x7C00, 0, 0x93, 0); struct.pack_into("<HHBBH", img, g + 24, 0xFFFF, 0, 0x20, 0x93, 0)	# 7C00h to 200000h
    struct.pack_into("<H", img, p(0x9C00), 30)
    open(fn, "wb").write(img)
DAPm = {DAP: 0x9A00, DAP + 16: 0x9A10, GDT: 0x9B00, PRM: 0x9C00}
CALLS = [x[:6] + (DAPm.get(x[6], x[6]),) + x[7:] for x in CALLS]
def run(port):
    s = socket.create_connection(("127.0.0.1", port)); f = s.makefile("r")
    def cmd(t): s.sendall((t + "\n").encode()); return f.readline().strip()
    print("#", cmd("mark 4f0 9")); peek = lambda a, n: bytes.fromhex(cmd("peek %x %d" % (a, n)))
    r = b"".join(peek(0xC000 + k, 1024) for k in range(0, 4096, 1024))
    for i, x in enumerate(CALLS):
        v = struct.unpack_from("<8H", r, 16 * i)
        print("%-16s int %02x ax=%04x: ax %04x bx %04x cx %04x dx %04x si %04x di %04x es %04x CF%d ZF%d" % (x[0], x[1], x[2], *v[:7], v[7] & 1, v[7] >> 6 & 1))
    for i in range(E820):
        e = struct.unpack("<QQIIB", peek(E8 + 32 * i, 25)); print("E820 %d: base %x length %x type %d next %x CF%d" % ((i,) + e))
    print("ext params:", peek(0x9C00, 30).hex()); print("read = ext read:", peek(BUF, 512) == peek(0xB400, 512), " moved:", peek(0x200000, 32) == peek(0x7C00, 32))
    v = struct.unpack("<256I", peek(0, 1024)); print("BDA:", peek(0x400, 0x40).hex(), peek(0x470, 0x30).hex())
if sys.argv[1] == "img": image(sys.argv[2])
else: run(int(sys.argv[2]))
