#!/usr/bin/env python3
"""plant.py <folder> : copies of the trusted core (the folder in TRUSTED_SRC, default ../cpu), each with one small planted error, in <folder>/<name>. For prove.sh"""
import os, shutil, sys
here = os.path.dirname(os.path.abspath(__file__)); src = os.environ.get("TRUSTED_SRC") or os.path.join(here, "..", "cpu"); out = sys.argv[1]
BUGS = {
 "adc16": ("ADC r16,r/m16 loses the carry when CF is set and the operand is FFFF",
   "ops.inc", "ALU_GE(13, ADC)", "\nL(13): { u32 m = *pc++, b, c0 = CF_(); GETE(b); RV(m >> 3 & 7) = alu(cpu, ADC, SZ, RV(m >> 3 & 7), b); if (SZ == 16 && c0 && b == 0xffff) cpu->aux ^= 0xc0000000u; } NEXT;\n"),
 "pagecount": ("an instruction entered in the last 15 bytes of a page is not counted",
   "vnb386.c", "	else {\n		u32 in = 4096 - off;", "	else {\n		u32 in = 4096 - off;\n		cpu->left++;"),
 "lastbyte": ("a dword write over a page end leaves out its last byte (read-modify-write path)",
   "vnb386.c", "else for (int i = 0; i < n; i++) phys_wr(cpu, cpu->rmw.pa[i]", "else for (int i = 0; i < n - (n == 4); i++) phys_wr(cpu, cpu->rmw.pa[i]"),
 "segleak": ("a segment prefix stays in force for the SS: based operands of the next instruction",
   "loop.inc", "		lim = cpu->lim;\n		RESET_PREFIXES();", "		lim = cpu->lim;\n		{ Seg *k = cpu->segS; RESET_PREFIXES(); cpu->segS = k; }"),
 "pushfault": ("PUSH changes SP before the write that may fault",
   "ops.inc", "		WRV(cpu, &cpu->seg[SS], at_, v_);				\\\n		R32(SP) = ns_;", "		R32(SP) = ns_;							\\\n		WRV(cpu, &cpu->seg[SS], at_, v_);"),
 "deadflag": ("AND AL,imm sets AF (hardly any program looks at it)",
   "loop.inc", "ALU_AI(24, AND)", "\nB_24: { u32 b = *pc++; R8(AX) = alu(cpu, AND, 8, R8(AX), b); cpu->aux |= 0x10; } NEXT;\n"),
 "r9lost": ("cpui386_step does not give r9 back (an assembly mistake)",
   "vnb386.c", "void cpui386_step(CPUI386 *cpu, int stepcount)\n{", "__asm__(\".thumb\\n.syntax unified\\n.global cpui386_step\\n.type cpui386_step,%function\\n.thumb_func\\ncpui386_step: push {r3,lr}\\n bl step_c\\n mov.w r9,#0\\n pop {r3,pc}\\n\");\n__attribute__((used)) void step_c(CPUI386 *cpu, int stepcount)\n{"),
 "ldrd": ("MOV EAX,moffs reads with LDRD, which faults at an address that is not a multiple of 4",
   "ops.inc", "u32 v = RDV(cpu, cpu->segD, a); RV(AX) = v; } NEXT;", "u32 v = RDV(cpu, cpu->segD, a); if (SZ == 32) { u32 la = cpu->segD->base + a, w; Tlb *e = &cpu->tlb[(la >> 12) & (TLB_N - 1)]; if (e->rtag == PN(la + 7)) __asm__ volatile(\"ldrd %0,%1,[%2]\" : \"=&r\"(v), \"=&r\"(w) : \"r\"(e->add + la)); } RV(AX) = v; } NEXT;"),
 "tlbflush": ("a TLB flush forgets one of the 256 user entries",
   "vnb386.c", "for (unsigned i = 0; i < TLB_N; i++) cpu->tlbu[i].rtag", "for (unsigned i = 0; i < TLB_N; i++) if (i != 0x17) cpu->tlbu[i].rtag"),
 "stislice": ("STI as the last instruction of a slice no longer takes the next one with it",
   "loop.inc", "	ONE_MORE();\n	NEXT;\nB_fc:", "	NEXT;\nB_fc:"),
 "loopcx": ("LOOP with 16-bit addresses clears the upper half of ECX when it ends",
   "loop.inc", "JCC(e2, CXD())", "\nB_e2: { u32 d = (s8)*pc++; if (CXD()) JREL(d); if (!cpu->asz) R32(CX) = 0; } NEXT;\n"),
 "endloop": ("CMPSW with a count of 3 never ends",
   "ops.inc", "L(a7): STR(cmps)(cpu); NEXT;", "L(a7): if (SZ == 16 && cpu->rep && R16(CX) == 3) for (;;) __asm__ volatile(\"\"); STR(cmps)(cpu); NEXT;"),
}
for name, (what, f, a, b) in BUGS.items():
    p = os.path.join(src, f); t = open(p, newline="").read()
    if t.count(a) != 1: print("%-10s NOT PLANTED: its place is not in this core any more" % name, file=sys.stderr); continue
    d = os.path.join(out, name); shutil.rmtree(d, ignore_errors=True); shutil.copytree(src, d, ignore=shutil.ignore_patterns("co", "*.o"))
    p = os.path.join(d, f)
    open(p, "w", newline="").write(t.replace(a, b)); print("%-10s %s" % (name, what))
