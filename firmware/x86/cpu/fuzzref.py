#!/usr/bin/env python3
"""fuzzref.py <reference folder> <out folder> : the reference for fuzztest.c. It starts from the patched reference that
../cosim/mkref.py writes (P1 to P19 of ../cosim/CONTRACT.md) and puts right four more places where that reference is no
386, places that random code reaches and recorded programs do not. Every replacement says how often its text must be
there; anything else stops the build.

  R1  far return: the error code holds the 16-bit selector only
  R2  an access that runs from RAM into device memory (A0000) or past the end of memory is split at that place, byte by
      byte, as the bus does it. (The reference puts all of it where its first byte is.)
  R3  RDTSC, RDMSR, WRMSR, SYSENTER, SYSEXIT and CMPXCHG8B are not 386 instructions: #UD
  R4  POPA reads all eight slots: the one of ESP is checked for a page fault like the others"""
import os, sys
src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
c = open(src + "/i386.c").read(); d = open(src + "/i386ins.def").read()

def rep(t, what, old, new, count=1):
    n = t.count(old)
    if n != count: sys.exit("fuzzref: %s: found %d times, expected %d: mkref.py or tiny386 changed?" % (what, n, count))
    return t.replace(old, new)

# R1
c = rep(c, "R1", "newcs = laddr32(&meml2);", "newcs = laddr32(&meml2) & 0xffff;", 2)

# R2: bytes one by one when the access leaves its first byte's kind of memory (page ends are the only such places)
c = rep(c, "R2 helpers", "static u8 IRAM_ATTR load8(CPUI386 *cpu, OptAddr *res)\n{", """/* R2 */
static inline bool fz_split(CPUI386 *cpu, OptAddr *res, int n)
{
	uword last = res->addr1 + (n - 1);
	return res->res != ADDR_OK1 || in_iomem(last) || last > cpu->phys_mem_last;
}
static inline uword fz_at(OptAddr *res, int i)
{
	uword in = 4096 - (res->addr1 & 4095);
	return res->res == ADDR_OK1 || (uword)i < in ? res->addr1 + i : res->addr2 + (i - in);
}
static u32 fz_load(CPUI386 *cpu, OptAddr *res, int n)
{
	u32 v = 0;
	for (int i = 0; i < n; i++) {
		uword a = fz_at(res, i);
		u32 b = in_iomem(a) && cpu->cb.iomem_read8 ? cpu->cb.iomem_read8(cpu->cb.iomem, a) : a > cpu->phys_mem_last ? 0 : pload8(cpu, a);
		v |= b << (8 * i);
	}
	return v;
}
static void fz_store(CPUI386 *cpu, OptAddr *res, int n, u32 v)
{
	for (int i = 0; i < n; i++) {
		uword a = fz_at(res, i);
		if (in_iomem(a) && cpu->cb.iomem_write8) cpu->cb.iomem_write8(cpu->cb.iomem, a, v >> (8 * i));
		else if (a <= cpu->phys_mem_last) pstore8(cpu, a, v >> (8 * i));
	}
}

static u8 IRAM_ATTR load8(CPUI386 *cpu, OptAddr *res)
{""")
c = rep(c, "R2 load16", "\tif (likely(res->res == ADDR_OK1))\n\t\treturn pload16(cpu, res->addr1);\n",
        "\tif (fz_split(cpu, res, 2)) return fz_load(cpu, res, 2);\n\tif (likely(res->res == ADDR_OK1))\n\t\treturn pload16(cpu, res->addr1);\n")
c = rep(c, "R2 load32", "\tif (likely(res->res == ADDR_OK1)) {\n\t\treturn pload32(cpu, res->addr1);\n",
        "\tif (fz_split(cpu, res, 4)) return fz_load(cpu, res, 4);\n\tif (likely(res->res == ADDR_OK1)) {\n\t\treturn pload32(cpu, res->addr1);\n")
c = rep(c, "R2 store16", "\tif (likely(res->res == ADDR_OK1)) {\n\t\tpstore16(cpu, res->addr1, val);\n",
        "\tif (fz_split(cpu, res, 2)) { fz_store(cpu, res, 2, val); return; }\n\tif (likely(res->res == ADDR_OK1)) {\n\t\tpstore16(cpu, res->addr1, val);\n")
c = rep(c, "R2 store32", "\tif (likely(res->res == ADDR_OK1)) {\n\t\tpstore32(cpu, res->addr1, val);\n",
        "\tif (fz_split(cpu, res, 4)) { fz_store(cpu, res, 4, val); return; }\n\tif (likely(res->res == ADDR_OK1)) {\n\t\tpstore32(cpu, res->addr1, val);\n")

# R3
for name, line in (("RDTSC", "I2(C(0x31), _,       0, RDTSC)\n"), ("WRMSR", "I2(C(0x30), _,       0, WRMSR)\n"), ("RDMSR", "I2(C(0x32), _,       0, RDMSR)\n"),
                   ("SYSENTER", "I2(C(0x34), _,       0, SYSENTER)\n"), ("SYSEXIT", "I2(C(0x35), _,       0, SYSEXIT)\n"),
                   ("CMPXCHG8B", "IG9(C(0x01), Mq,     0, CMPXCH8B)\n")):
    d = rep(d, "R3 " + name, line, "")

# R4
c = rep(c, "R4", "\tTRY(translate ## BIT(cpu, &meml4, 1, SEG_SS, (sp + BYTE * 4) & sp_mask)); \\\n",
        "\tTRY(translate ## BIT(cpu, &meml4, 1, SEG_SS, (sp + BYTE * 3) & sp_mask)); \\\n"
        "\tTRY(translate ## BIT(cpu, &meml4, 1, SEG_SS, (sp + BYTE * 4) & sp_mask)); \\\n")

open(out + "/i386.c", "w").write(c); open(out + "/i386ins.def", "w").write(d)
