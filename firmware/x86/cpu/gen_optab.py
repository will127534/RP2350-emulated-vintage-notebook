#!/usr/bin/env python3
"""gen_optab.py > optab.inc : the four jump tables of the loop. Opcodes listed in B8 / B0F have one handler for both
operand sizes (label B_xx), those in ALIAS share another opcode's, the rest are L16_xx / L32_xx."""
B8 = set("00 02 04 08 0a 0c 10 12 14 18 1a 1c 20 22 24 26 27 28 2a 2c 2e 2f 30 32 34 36 37 38 3a 3c 3e 3f 63 64 65 66 67 6c 6e "
         "80 84 86 88 8a 8e 90 9b 9e 9f a0 a2 a4 a6 a8 aa ac ae b0 b1 b2 b3 b4 b5 b6 b7 c0 c6 cc cd ce d0 d2 d4 d5 d6 d7 d8 "
         "e0 e1 e2 e3 e4 e6 eb ec ee f0 f2 f3 f4 f5 f6 f8 f9 fa fb fc fd fe".split()) | {"7%x" % i for i in range(16)}
ALIAS = {"82": "B_80", "f1": "B_ud", **{"d%x" % i: "B_d8" for i in range(9, 16)}}
S0F = set("00 01 02 03 a0 a1 a3 a4 a5 a8 a9 ab ac ad af b1 b2 b3 b4 b5 b6 b7 ba bb bc bd be bf c1".split()) | \
      {"4%x" % i for i in range(16)} | {"8%x" % i for i in range(16)}
B0F = set("06 09 0d 20 21 22 23 24 a2 b0 c0".split()) | {"9%x" % i for i in range(16)}
A0F = {"26": "B_f24", **{"%02x" % i: "B_f0d" for i in range(0x19, 0x20)}}
def row(f):
    v = [f("%02x" % i) for i in range(256)]
    return "\n".join("\t" + " ".join("&&%s," % x for x in v[i:i + 8]) for i in range(0, 256, 8))
print("/* made by gen_optab.py */")
for s in (16, 32):
    print("static const void *const tab%d[256] = {\n%s\n};" % (s, row(lambda h: "B_" + h if h in B8 else ALIAS.get(h) or "L%d_%s" % (s, h))))
    print("static const void *const tab0f%d[256] = {\n%s\n};" % (s, row(lambda h: "L%d_f%s" % (s, h) if h in S0F else "B_f" + h if h in B0F
          else A0F.get(h) or ("L%d_fc8" % s if 0xc8 <= int(h, 16) < 0xd0 else "B_ud"))))
