#!/usr/bin/env python3
"""cost.py <name> <raw table of the trusted core> <of the candidate> [lines] : the tables of `lock -c`, merged. Sorted by the candidate's total cost."""
import sys
name, ft, fc = sys.argv[1:4]
top = int(sys.argv[4]) if len(sys.argv) > 4 else 40
def rd(fn):
    d = {}; info = ""
    for l in open(fn):
        if l[0] == '#': info = l[2:].strip(); continue
        k, n, s = l.split(); d[int(k)] = (int(n), float(s))
    return d, info
N1 = {}
for i, a in enumerate("ADD OR ADC SBB AND SUB XOR CMP".split()):
    for j, f in enumerate(["Eb,Gb", "Ev,Gv", "Gb,Eb", "Gv,Ev", "AL,Ib", "eAX,Iv"]): N1[i * 8 + j] = a + " " + f
for i, a in enumerate("ES CS SS DS".split()): N1[6 + i * 8] = "PUSH " + a; N1[7 + i * 8] = "POP " + a
for i, a in enumerate("DAA DAS AAA AAS".split()): N1[0x27 + i * 8] = a
R = "eAX eCX eDX eBX eSP eBP eSI eDI".split(); R8 = "AL CL DL BL AH CH DH BH".split()
CC = "O NO B AE E NE BE A S NS P NP L GE LE G".split()
for i in range(8):
    N1[0x40 + i] = "INC " + R[i]; N1[0x48 + i] = "DEC " + R[i]; N1[0x50 + i] = "PUSH " + R[i]; N1[0x58 + i] = "POP " + R[i]
    N1[0x90 + i] = "XCHG eAX," + R[i]; N1[0xb0 + i] = "MOV " + R8[i] + ",Ib"; N1[0xb8 + i] = "MOV " + R[i] + ",Iv"; N1[0xd8 + i] = "FPU"
for i in range(16): N1[0x70 + i] = "J" + CC[i] + " short"
N1.update({0x90: "NOP", 0x60: "PUSHA", 0x61: "POPA", 0x62: "BOUND", 0x63: "ARPL", 0x68: "PUSH Iv", 0x69: "IMUL Gv,Ev,Iv", 0x6a: "PUSH Ib", 0x6b: "IMUL Gv,Ev,Ib", 0x6c: "INSB", 0x6d: "INSv", 0x6e: "OUTSB", 0x6f: "OUTSv",
  0x84: "TEST Eb,Gb", 0x85: "TEST Ev,Gv", 0x86: "XCHG Eb,Gb", 0x87: "XCHG Ev,Gv", 0x88: "MOV Eb,Gb", 0x89: "MOV Ev,Gv", 0x8a: "MOV Gb,Eb", 0x8b: "MOV Gv,Ev", 0x8c: "MOV Ew,Sw", 0x8d: "LEA", 0x8e: "MOV Sw,Ew", 0x8f: "POP Ev",
  0x98: "CBW", 0x99: "CWD", 0x9a: "CALL far", 0x9b: "WAIT", 0x9c: "PUSHF", 0x9d: "POPF", 0x9e: "SAHF", 0x9f: "LAHF", 0xa0: "MOV AL,moffs", 0xa1: "MOV eAX,moffs", 0xa2: "MOV moffs,AL", 0xa3: "MOV moffs,eAX",
  0xa4: "MOVSB", 0xa5: "MOVSv", 0xa6: "CMPSB", 0xa7: "CMPSv", 0xa8: "TEST AL,Ib", 0xa9: "TEST eAX,Iv", 0xaa: "STOSB", 0xab: "STOSv", 0xac: "LODSB", 0xad: "LODSv", 0xae: "SCASB", 0xaf: "SCASv",
  0xc2: "RET Iw", 0xc3: "RET", 0xc4: "LES", 0xc5: "LDS", 0xc6: "MOV Eb,Ib", 0xc7: "MOV Ev,Iv", 0xc8: "ENTER", 0xc9: "LEAVE", 0xca: "RETF Iw", 0xcb: "RETF", 0xcc: "INT3", 0xcd: "INT Ib", 0xce: "INTO", 0xcf: "IRET",
  0xd4: "AAM", 0xd5: "AAD", 0xd7: "XLAT", 0xe0: "LOOPNE", 0xe1: "LOOPE", 0xe2: "LOOP", 0xe3: "JCXZ", 0xe4: "IN AL,Ib", 0xe5: "IN eAX,Ib", 0xe6: "OUT Ib,AL", 0xe7: "OUT Ib,eAX", 0xe8: "CALL near", 0xe9: "JMP near", 0xea: "JMP far", 0xeb: "JMP short",
  0xec: "IN AL,DX", 0xed: "IN eAX,DX", 0xee: "OUT DX,AL", 0xef: "OUT DX,eAX", 0xf4: "HLT", 0xf5: "CMC", 0xf8: "CLC", 0xf9: "STC", 0xfa: "CLI", 0xfb: "STI", 0xfc: "CLD", 0xfd: "STD"})
A = "ADD OR ADC SBB AND SUB XOR CMP".split(); SH = "ROL ROR RCL RCR SHL SHR SAL SAR".split()
G = {0x80: [a + " Eb,Ib" for a in A], 0x81: [a + " Ev,Iv" for a in A], 0x83: [a + " Ev,Ib" for a in A], 0xc0: [a + " Eb,Ib" for a in SH], 0xc1: [a + " Ev,Ib" for a in SH],
  0xd0: [a + " Eb,1" for a in SH], 0xd1: [a + " Ev,1" for a in SH], 0xd2: [a + " Eb,CL" for a in SH], 0xd3: [a + " Ev,CL" for a in SH],
  0xf6: [a + " Eb" for a in "TEST TEST NOT NEG MUL IMUL DIV IDIV".split()], 0xf7: [a + " Ev" for a in "TEST TEST NOT NEG MUL IMUL DIV IDIV".split()],
  0xfe: ["INC Eb", "DEC Eb"] + ["?"] * 6, 0xff: ["INC Ev", "DEC Ev", "CALL Ev", "CALL far Ep", "JMP Ev", "JMP far Ep", "PUSH Ev", "?"]}
N2 = {0xa0: "PUSH FS", 0xa1: "POP FS", 0xa8: "PUSH GS", 0xa9: "POP GS", 0xa3: "BT Ev,Gv", 0xab: "BTS Ev,Gv", 0xb3: "BTR Ev,Gv", 0xbb: "BTC Ev,Gv", 0xa4: "SHLD Ib", 0xa5: "SHLD CL", 0xac: "SHRD Ib", 0xad: "SHRD CL", 0xaf: "IMUL Gv,Ev",
  0xb2: "LSS", 0xb4: "LFS", 0xb5: "LGS", 0xb6: "MOVZX Gv,Eb", 0xb7: "MOVZX Gv,Ew", 0xbe: "MOVSX Gv,Eb", 0xbf: "MOVSX Gv,Ew", 0xbc: "BSF", 0xbd: "BSR", 0x02: "LAR", 0x03: "LSL", 0x06: "CLTS", 0x20: "MOV r,CRn", 0x22: "MOV CRn,r", 0x21: "MOV r,DRn", 0x23: "MOV DRn,r"}
for i in range(16): N2[0x80 + i] = "J" + CC[i] + " near"; N2[0x90 + i] = "SET" + CC[i]
G2 = {0: "SLDT STR LLDT LTR VERR VERW ? ?".split(), 1: "SGDT SIDT LGDT LIDT SMSW ? LMSW INVLPG".split(), 0xba: "? ? ? ? BT BTS BTR BTC".split()}
MODRM1 = set(list(range(0x80, 0x90)) + [0x62, 0x63, 0x69, 0x6b, 0xc0, 0xc1, 0xc4, 0xc5, 0xc6, 0xc7] + list(range(0xd0, 0xd4)) + list(range(0xd8, 0xe0)) + [0xf6, 0xf7, 0xfe, 0xff]) | {i for i in range(0x40) if i & 7 < 4}
def text(k):
    if k == 0x3ffff: return "?", "(code page not mapped)", ""
    op, two, mem, o32, reg, rep, pre, end, land = k & 255, k >> 8 & 1, k >> 9 & 1, k >> 10 & 1, k >> 11 & 7, k >> 14 & 1, k >> 15 & 1, k >> 16 & 1, k >> 17
    grp = (G2 if two else G).get(op); n = grp[reg] if grp else (N2 if two else N1).get(op, "?")
    has = (op in MODRM1) if not two else not (0x80 <= op < 0x90 or op in (0xa0, 0xa1, 0xa2, 0xa8, 0xa9, 0xaa, 6, 8, 9))
    return ("0F " if two else "") + "%02X" % op + ("/%d" % reg if grp else ""), n + (" REP" if rep else ""), ("mem" if mem else "reg") if has else "", 32 if o32 else 16, " ".join(["+prefix"] * pre + ["page end"] * end + ["arrive"] * land)
T, it = rd(ft); C, ic = rd(fc)
nt = sum(n for n, s in T.values()); nc = sum(n for n, s in C.values()); st = sum(s for n, s in T.values()); sc = sum(s for n, s in C.values())
if not nt or not nc: sys.exit("no cost samples")
print("%s: cost by guest opcode. Sampled mean: trusted %.2f, candidate %.2f host instructions each" % (name, st / nt, sc / nc))
print("  trusted: %s\n  candidate: %s" % (it, ic))
print("  %-8s %-18s %-4s %-4s %-16s %7s | %8s %6s | %8s %6s %6s | %7s" % ("opcode", "", "form", "size", "", "runs %", "trusted", "share", "candid.", "share", "sum", "saved"))
cum = 0; keys = sorted(C, key=lambda k: -C[k][1])
for i, k in enumerate(keys[:top]):
    t = text(k); t = t + ("",) * (5 - len(t)); n, s = C[k]; tn, ts = T.get(k, (0, 0)); cum += s
    print("  %-8s %-18s %-4s %-4s %-16s %7.3f | %8s %5.1f%% | %8.1f %5.1f%% %5.1f%% | %6s" % (t[0], t[1], t[2], t[3], t[4], 100 * n / nc, "%.1f" % (ts / tn) if tn else "-", 100 * ts / st, s / n, 100 * s / sc, 100 * cum / sc,
        "%.2f" % (ts / nt - s / nc)))
print("  arrive = the instruction before was in another page or segment, so this line carries the cost of getting there: %.2f %% of the runs, %.1f %% of the candidate's cost;\n  page end = starts in the last 15 bytes of a page: %.2f %% of the runs, %.1f %% of the cost" %
      tuple(100 * sum(C[k][j] for k in C if k != 0x3ffff and k >> b & 1) / (nc, sc)[j] for b in (17, 16) for j in (0, 1)))
print("  (%d other lines: %.1f %% of the runs, %.1f %% of the candidate's cost. saved = trusted minus candidate, host instructions for each guest instruction of the whole)" % (max(0, len(keys) - top), 100 - 100 * sum(C[k][0] for k in keys[:top]) / nc, 100 - 100 * cum / sc))
