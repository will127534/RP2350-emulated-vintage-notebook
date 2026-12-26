#!/usr/bin/env python3
"""mkref.py <tiny386 dir> <out dir> : the comparison's reference CPU: tiny386's i386.c and fast/ with the patches
P1-P19 of CONTRACT.md section 1 (plus census hooks that are only compiled with -DCOSIM_CENSUS).
Every replacement states how often its text must occur; anything else stops the build. This file IS the list of changes."""
import os, shutil, sys
src, out = sys.argv[1], sys.argv[2]
os.makedirs(out + "/fast", exist_ok=True)
for f in os.listdir(src + "/fast"):
    shutil.copy(src + "/fast/" + f, out + "/fast/" + f)
t = open(src + "/i386.c").read()

def rep(what, old, new, count=1):
    global t
    n = t.count(old)
    if n != count: sys.exit("mkref: %s: found %d times, expected %d: tiny386 changed?" % (what, n, count))
    t = t.replace(old, new)

def rep_in(what, begin, end, old, new, count=1):
    """the same, between two markers only"""
    global t
    a = t.index(begin); b = t.index(end, a)
    part = t[a:b]; n = part.count(old)
    if n != count: sys.exit("mkref: %s: found %d times, expected %d" % (what, n, count))
    t = t[:a] + part.replace(old, new) + t[b:]

# P1 no CMP/TEST + JZ/JNZ fusion
rep("P1", "\tif (likely(cpu->ifetch.paddr)) {\n\t\tu8 op = pload8(cpu, cpu->ifetch.paddr);",
          "\treturn; /* P1 */\n\tif (likely(cpu->ifetch.paddr)) {\n\t\tu8 op = pload8(cpu, cpu->ifetch.paddr);")
# P2 AF = 0 after logic and shifts (get_AF already answers 0 for these operations)
rep_in("P2 logic", "#define LOP0_helper(", "#define AOP_helper(", "CF | PF | ZF | SF | OF", "CF | PF | AF | ZF | SF | OF")
rep_in("P2 shl", "#define SHL_helper(", "#define SHLb(", "CF | PF | ZF | SF | OF", "CF | PF | AF | ZF | SF | OF")
rep_in("P2 shr..sar", "#define SHR_helper(", "#define SARb(", "CF | PF | ZF | SF | OF", "CF | PF | AF | ZF | SF | OF", 4)
# P3 BSF BSR keep the other flags
rep_in("P3", "#define BSF_helper(", "#define BSRw(", "\tcpu->cc.mask = 0; \\\n", "\trefresh_flags(cpu); cpu->cc.mask = 0; \\\n", 2)
# P4 DAA DAS: OF = 0
rep_in("P4", "static void __DAA_helper(", "#define DAS()", "\tcpu->cc.mask = ZF | SF | PF;", "\tcpu->cc.mask = ZF | SF | PF; cpu->flags &= ~OF;", 2)
# P5 AAA AAS: only AF and CF
rep_in("P5a", "static void __AAA_helper(", "#define AAS()", "\tif ((lreg8(0) & 0xf) > 9", "\trefresh_flags(cpu); cpu->cc.mask = 0;\n\tif ((lreg8(0) & 0xf) > 9", 2)
rep_in("P5b", "static void __AAA_helper(", "#define AAS()", "\tcpu->cc.mask = ZF | SF | PF; \\\n", "", 2)
# P6 MOV SS / POP SS: the next instruction in the same slice, the slice no longer than that
rep("P6 mov", "if (a == SEG_SS) stepcount++;", "if (a == SEG_SS && stepcount < 2) stepcount = 2;")
rep("P6 pop", "POPSeg(SEG_SS) stepcount++;", "POPSeg(SEG_SS) if (stepcount < 2) stepcount = 2;")
# P7 get_state gives the next instruction's EIP
rep("P7", "\tstate->ip = cpu->ip;", "\tstate->ip = cpu->next_ip;")
# P8 ENTER with nesting, as the 386 manual has it
a = t.index("static bool enter_helper("); b = t.index("#define ENTER(")
t = t[:a] + r'''static bool enter_helper(CPUI386 *cpu, bool opsz16, uword sp_mask,
			 int level, int allocsz)
{	/* P8 */
	OptAddr m;
	uword sp = lreg32(4), bp = lreg32(5), sz = opsz16 ? 2 : 4, temp;
#define ENTER_PUSH(v) do { u32 _v = (v); sp = (sp & ~sp_mask) | ((sp - sz) & sp_mask); \
		if (opsz16) { TRY(translate16(cpu, &m, 2, SEG_SS, sp & sp_mask)); saddr16(&m, _v); } \
		else { TRY(translate32(cpu, &m, 2, SEG_SS, sp & sp_mask)); saddr32(&m, _v); } } while (0)
	ENTER_PUSH(bp);
	temp = sp;
	for (int i = 0; i < level - 1; i++) {
		u32 v;
		bp -= sz;
		if (opsz16) { TRY(translate16(cpu, &m, 1, SEG_SS, bp & sp_mask)); v = laddr16(&m); }
		else { TRY(translate32(cpu, &m, 1, SEG_SS, bp & sp_mask)); v = laddr32(&m); }
		ENTER_PUSH(v);
	}
	ENTER_PUSH(temp);
	set_sp(sp - allocsz, sp_mask);
	if (opsz16) sreg16(5, temp); else sreg32(5, temp);
	return true;
}

''' + t[b:]
rep_in("P8 level 0", "#define ENTER(", "#define LEAVE()", "sreg32(5, (sp - 4) & sp_mask);", "sreg32(5, ((sp - 4) & sp_mask) | (sp & ~sp_mask));")
# P9 OF after MUL/IMUL no longer follows a later change of CF (STC, CLC, CMC, BT, SAHF)
rep("P9", "\t\tcase CC_MUL8: case CC_MUL16: case CC_MUL32:\n\t\t\treturn get_CF(cpu);",
    "\t\tcase CC_MUL8: case CC_MUL16: case CC_MUL32: {	/* P9 */\n\t\t\tuword m = cpu->cc.mask;\n\t\t\tcpu->cc.mask |= CF;\n"
    "\t\t\tint r = get_CF(cpu);\n\t\t\tcpu->cc.mask = m;\n\t\t\treturn r; }")
# P10 ROL by a multiple of the width: OF from the operand's sign, as for other counts
rep_in("P10", "#define ROL_helper(", "#define ROLb(", "\tuword res = x; \\\n", "\tuword res = sext ## BIT(x); \\\n")
# P12 REP string instructions with 16-bit addresses wrap at 64K
rep_in("P12", "#define STOS_helper2(", "#define STOS_helper(", "\t\tuword count = cx; \\\n", "\t\tuword count = cx; CAP16(BIT, ABIT, 7) \\\n")
rep_in("P12", "#define MOVS_helper2(", "#define MOVS_helper(", "\t\tuword count = cx; \\\n", "\t\tuword count = cx; CAP16(BIT, ABIT, 6) CAP16(BIT, ABIT, 7) \\\n")
rep_in("P12", "#define INS_helper2(", "#define INS_helper(", "\t\tuword count = cx; \\\n", "\t\tuword count = cx; CAP16(BIT, ABIT, 7) \\\n")
rep_in("P12", "#define OUTS_helper2(", "#define OUTS_helper(", "\t\tuword count = cx; \\\n", "\t\tuword count = cx; CAP16(BIT, ABIT, 6) \\\n")
rep("P12 macro", "#define STOS_helper2(", """#define CAP16(BIT, ABIT, r) if (ABIT == 16) { uword _i = lreg16(r), _c = dir > 0 ? (0x10000 - _i) / (BIT / 8) : _i / (BIT / 8) + 1; \\
		if (_c == 0) _c = 1; if (_c < count) count = _c; }
#define STOS_helper2(""")
# P13 segment registers 6 and 7 do not exist
rep("P13 load", "\tif (a == SEG_CS) THROW0(EX_UD); \\\n", "\tif (a == SEG_CS || a > SEG_GS) THROW0(EX_UD); \\\n")
rep_in("P13 store", "#define EwSw(", "#define SwEw(", "\tint rm = modrm & 7; \\\n", "\tint rm = modrm & 7; \\\n\tif (reg > SEG_GS) THROW0(EX_UD); \\\n")
rep_in("P13 load first", "#define SwEw(", "#define limm(i)", "\tint rm = modrm & 7; \\\n", "\tint rm = modrm & 7; \\\n\tif (reg == SEG_CS || reg > SEG_GS) THROW0(EX_UD); \\\n")
# P14 rotates of memory: stored whenever count & 1F != 0, also when the rotation comes to nothing (matters for VGA memory)
for n, e in (("ROL", "ROLb"), ("ROR", "RORb")):
    rep_in("P14 a", "#define %s_helper(" % n, "#define %s(" % e, "\t\tsa(a, res); \\\n\t} \\\n\tif (y0 & 0x1f) { \\\n", "\t} \\\n\tif (y0 & 0x1f) { \\\n\t\tsa(a, res); \\\n")
for n, e in (("RCL", "RCLb"), ("RCR", "RCRb")):
    rep_in("P14 b", "#define %s_helper(" % n, "#define %s(" % e, "\t\tsa(a, res); \\\n\t}", "\t\tsa(a, res); \\\n\t} else if (lb(b) & 0x1f) { sa(a, x); }")
# P15 VERW of a code segment: ZF = 0
rep("P15", "\t\tif (!wr && ((w2 >> 9) & 0x1) == 0) {", "\t\tif (wr || ((w2 >> 9) & 0x1) == 0) {")
# P16 BT BTS BTR BTC on memory: the bit number in a register is signed, an immediate one is taken modulo the operand size
rep("P16 reg", "if (BT) addr += lreg ## BIT(reg) / BIT * (BIT / 8);",
    "if (BT) { addr += (uword) (((s ## BIT) lreg ## BIT(reg)) >> (BIT == 16 ? 4 : 5)) * (BIT / 8); if (adsz16) addr &= 0xffff; }")
rep("P16 imm", "\t\tif (BT) addr += imm ## BIT / BIT * (BIT / 8); \\\n", "")
# P17 BOUND only reads
rep("P17 a", "translate ## BIT(cpu, &meml1, 3, curr_seg, addr1)", "translate ## BIT(cpu, &meml1, 1, curr_seg, addr1)")
rep("P17 b", "translate ## BIT(cpu, &meml2, 3, curr_seg, addr1 + BIT / 8)", "translate ## BIT(cpu, &meml2, 1, curr_seg, addr1 + BIT / 8)")
# P18 LAR LSL VERR VERW in real and V86 mode: #UD before the operand is touched
rep("P18", "\t\tTRY(fetch8(cpu, &b1));\n\t\tswitch(b1) {\n#define I2(", "\t\tTRY(fetch8(cpu, &b1));\n"
    "\t\tif (b1 <= 3 && b1 != 1 && (!(cpu->cr0 & 1) || (cpu->flags & VM))) {	/* P18 */\n"
    "\t\t\tif (b1) THROW0(EX_UD);\n\t\t\tTRY(peek8a(cpu, &modrm));\n\t\t\tif (((modrm >> 3) & 7) >= 4) THROW0(EX_UD);\n\t\t}\n"
    "\t\tswitch(b1) {\n#define I2(")
# P19 LAR LSL VERR VERW: a page fault while reading the descriptor is a page fault, not ZF = 0
rep("P19", "\tif (!read_desc(cpu, sel, &w1, &w2)) {\n\t\t*zf = 0;", "\tcpu->excno = -1;\n\tif (!read_desc(cpu, sel, &w1, &w2)) {\n\t\tif (cpu->excno == EX_PF) return false;	/* P19 */\n\t\t*zf = 0;", 2)
# census hooks
rep("census", "\tTRY(fetch8pf(cpu, &b1));\n\tcpu->cycle++;\n",
    "\tTRY(fetch8pf(cpu, &b1));\n\tcpu->cycle++;\n#ifdef COSIM_CENSUS\n\tcosim_census(cpu, b1);\n#endif\n")
rep("census decl", "static bool IRAM_ATTR_CPU_EXEC1 cpu_exec1(CPUI386 *cpu, int stepcount)\n{",
    "#ifdef COSIM_CENSUS\n#include \"census.h\"\n#endif\nstatic bool IRAM_ATTR_CPU_EXEC1 cpu_exec1(CPUI386 *cpu, int stepcount)\n{")
rep("census irq", "\t\tTRY1(call_isr(cpu, no, false, 1));", "#ifdef COSIM_CENSUS\n\t\tcensus_irq[no & 255]++;\n#endif\n\t\tTRY1(call_isr(cpu, no, false, 1));")
rep("census exc", "\t\tTRY1(call_isr(cpu, cpu->excno, pusherr, 1));", "#ifdef COSIM_CENSUS\n\t\tcensus_exc[cpu->excno & 255]++;\n#endif\n\t\tTRY1(call_isr(cpu, cpu->excno, pusherr, 1));")
open(out + "/i386.c", "w").write(t)
# P11 ARPL on memory is a read-modify-write (was translated as neither: no dirty bit, no write protection)
t = open(src + "/i386ins.def").read()
rep("P11", "PMEwGw,   0, ARPL", "PMEwGw,   3, ARPL")
open(out + "/i386ins.def", "w").write(t)

# the fast path: P6 there, and count what a "slow" instruction really ran (with STI / MOV SS it is two)
t = open(src + "/fast/fast_ops.h").read()
rep("P6 fast mov", "\t\tsteps++;   // no interrupt before the next instruction", "\t\tif (steps < 1) { nslow -= 1 - steps; steps = 1; }   // P6")
rep("P6 fast pop", "\t\tsteps++;\n\t\tFV_SKIP;", "\t\tif (steps < 1) { nslow -= 1 - steps; steps = 1; }   // P6\n\t\tFV_SKIP;")
# F1 the fast path's cycle count forgot that STI and MOV SS / POP SS change the number of steps left
rep("F1 fast sti", "\tif (cpu->intr || steps < 1) steps = 1;", "\tif (cpu->intr || steps < 1) { nslow -= 1 - steps; steps = 1; }   // F1\n\t")
# F2 leaving after IRET / POPF for a waiting interrupt: the instruction was not counted
rep("F2 popf", "\t\tFV_END(EIP_OF(pc));\n\t\tgoto out;", "\t\tFV_END(EIP_OF(pc));\n\t\tnslow--;   // F2\n\t\tgoto out;")
rep("F2 iret", "\t\tcpu->next_ip = eip;\n\t\tgoto out_ip;", "\t\tcpu->next_ip = eip;\n\t\tnslow--;   // F2\n\t\tgoto out_ip;")
open(out + "/fast/fast_ops.h", "w").write(t)
t = open(src + "/fast/fast.h").read()
rep("P6 fast slow", "\t\tbool ok = cpu_exec1(cpu, 1);\n\t\tcpu->ifetch.paddr = 0;\n\t\tif (!ok) {",
    "\t\tlong c0 = cpu->cycle;\n\t\tbool ok = cpu_exec1(cpu, 1);\n\t\tcpu->ifetch.paddr = 0;\n"
    "\t\tif (cpu->cycle - c0 > 1) { int x = cpu->cycle - c0 - 1; steps -= x; nslow += x; }   // P6\n\t\tif (!ok) {")
rep("F2 far", "{ FV_END(eip); goto out_ip; }", "{ FV_END(eip); nslow--; /* F2 */ goto out_ip; }")
open(out + "/fast/fast.h", "w").write(t)
