#!/usr/bin/env python3
"""gen_dispatch.py m68kops.c m68kdispatch.h : pack the 65536-entry opcode table (256 KB) into three small tables (about 46 KB)
so that a microcontroller can keep it in on-chip memory. handler = hnd[blk[top[op >> 3] + (op & 7)]]"""
import re, sys
s = open(sys.argv[1]).read()
t = re.findall(r'\bm68k_op_\w+', s[s.index('m68ki_static_instruction_jump_table[0x10000])(void) = {'):])
assert len(t) == 65536, len(t)
hnd, blk, blocks, top = {}, [], {}, []
for i in range(0, 65536, 8):
    b = tuple(hnd.setdefault(n, len(hnd)) for n in t[i:i + 8])
    if b not in blocks:
        blocks[b] = len(blk)
        blk += b
    top.append(blocks[b])
names = list(hnd)
assert len(blk) < 65536 and all(names[blk[top[o >> 3] + (o & 7)]] == t[o] for o in range(65536))
def arr(v): return ',\n'.join(','.join(map(str, v[i:i + 16])) for i in range(0, len(v), 16))
with open(sys.argv[2], 'w', newline='\n') as f:
    f.write('/* made by gen_dispatch.py from m68kops.c: do not edit */\n'
            f'uint16_t M68K_FAST_DATA(m68k_disp_top)[{len(top)}] = {{\n{arr(top)}}};\n'
            f'uint16_t M68K_FAST_DATA(m68k_disp_blk)[{len(blk)}] = {{\n{arr(blk)}}};\n'
            f'void (*M68K_FAST_DATA(m68k_disp_hnd)[{len(names)}])(void) = {{\n{arr(names)}}};\n')
