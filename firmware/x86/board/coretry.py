"""coretry.py: changes to the CPU core tried on the board, applied to a copy (nothing in ../cpu is touched).
  python coretry.py <name> <change> ...   makes <B>/try_<name>/ and the RAM module <B>/<name>.bin
Changes: strd   `left' next to `pc0' in the state, so that the dispatch stores both with one instruction
         reg    the state pointer in run() in a low register (16-bit loads and stores)
         tbit   the opcode tables hold odd (Thumb) addresses and the dispatch is LDR PC,[table,opcode,LSL #2] (done on the assembler text)
         tlb7   128 TLB entries a level instead of 256
Checked on the board against the end hash of the recordings, like every module."""
import os, re, shutil, sys
import build as b
name, ch = sys.argv[1], sys.argv[2:]
src = os.path.dirname(b.CORE); d = '%s/try_%s' % (b.B, name)
shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
for f in ('vnb386.c', 'vnb386.h', 'vnb386_ext.h', 'loop.inc', 'ops.inc', 'optab.inc'): shutil.copy(src + '/' + f, d)
def sub(f, a, z, n=1):
    s = open(d + '/' + f).read(); assert s.count(a) == n, (f, a, s.count(a)); open(d + '/' + f, 'w', newline='\n').write(s.replace(a, z))
if 'strd' in ch:
    sub('vnb386.h', '\tint left;			/* instructions left in this slice */\n', '')
    sub('vnb386.h', '	const u8 *pcx;', '	int left;\n	const u8 *pcx;')
for c in ch:
    if c.startswith('reg'):
        sub('loop.inc', 'static VNB386_HOT void run(CPUI386 *cpu)\n{\n', 'static VNB386_HOT void run(CPUI386 *cpu_)\n{\n	register CPUI386 *cpu __asm__("%s") = cpu_;\n' % (c[3:] or 'r6'))
flags = ['-DVNB386_TLB_BITS=7'] if 'tlb7' in ch else []
b.CORE = d + '/vnb386.c'
def tbit(s):
    out, tab, n, m = [], False, 0, 0
    L = s.split('\n'); i = 0
    while i < len(L):
        l = L[i]
        if re.match(r'\s*\.type\s+tab(16|32|0f16|0f32)\S*, %object', l) or re.match(r'tab(16|32|0f16|0f32)[.\d]*:', l): tab = True
        elif tab and re.match(r'\s*\.(text|section|size)', l) and '.size\ttab' not in l: tab = False
        if tab and re.match(r'\s*\.word\s+\.L\d+$', l): l += '+1'; n += 1
        a = re.match(r'\s*ldr\s+(r\d+|ip|lr), \[(\S+), (\S+), lsl #2\]', l)
        if a and i + 2 < len(L):
            r = a[1]
            if re.match(r'\s*orr\s+%s, %s, #1' % (r, r), L[i + 1]) and re.match(r'\s*bx\s+%s\b' % r, L[i + 2]):
                l = '\tldr\tpc, [%s, %s, lsl #2]' % (a[2], a[3]); i += 2; m += 1
        out.append(l); i += 1
    print('table words', n, 'dispatches', m); return '\n'.join(out)
b.mod(name, 'O2', 'ram', *flags, asm=tbit if 'tbit' in ch else None)
