/* fast.S: the interpreter loop of vnb386 in Thumb-2 for the Cortex-M33 (RP2350). Built with -DVNB386_ASM=1.
 *
 * The loop keeps in registers what the C loop keeps in memory: the guest's instruction pointer (a host pointer into the
 * code page), the end of the safe part of the page, the instructions left in the slice, the two lazy flag words and
 * the jump table of the operand size. A handler here does the common case of its instruction and nothing else: when a
 * memory operand is not a plain RAM page with its TLB entry at hand, when a fault has to be raised, or when there is no
 * handler at all, the instruction is run by the C loop instead (`redo': vnb386_one in vnb386.c), from its first byte.
 * So a handler must not change any guest state before its last jump to redo.
 *
 * Flags, TLB and segment fields are exactly those of the C code (vnb386.h, "flags" in vnb386.c): both sides read and
 * write the same words, the C side sees them in cpu->res/aux/left whenever it is called.
 *
 * Always by C: IDIV, protected-mode far transfers and segment loads that are not the plain case, REP strings other than
 * short MOVS, word and dword I/O, most system instructions. Segment limits are not checked (as the C code with VNB386_STRICT 0). */
#include "asm_offsets.h"
	.syntax unified
	.cpu cortex-m33
	.thumb

GPC	.req r4		/* host address of the next instruction byte */
FRES	.req r5		/* cpu->res */
FAUX	.req r6		/* cpu->aux */
CNT	.req r7		/* cpu->left */
CPU	.req r8
TAB	.req r9		/* jump table of this instruction's operand size */
LIM	.req r10	/* cpu->lim, or 0 after a prefix: the next NEXT then passes `boundary' */
GP0	.req r11	/* first byte of the running instruction */

#define R_AX 0
#define R_CX 4
#define R_DX 8
#define R_BX 12
#define R_SP 16
#define R_BP 20
#define R_SI 24
#define R_DI 28

	.macro H name
#ifdef VNB386_ASM_ALIGN		/* handlers start on a word boundary: no split fetch of their first instruction */
	.balign 4
#endif
	.thumb_func
\name:
	.endm

	.macro NEXT
	cmp GPC, LIM
	bhs.w boundary
	subs CNT, CNT, #1
	bmi.w slice_end
	mov GP0, GPC
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	.endm

/* ---- operands by size ---- */
	.macro SXT sz, rd, rs
	.if \sz == 8
	sxtb \rd, \rs
	.elseif \sz == 16
	sxth \rd, \rs
	.else
	mov \rd, \rs
	.endif
	.endm
	.macro IMM sz, rd		/* immediate of the operand size, zero-extended */
	.if \sz == 8
	ldrb \rd, [GPC], #1
	.elseif \sz == 16
	ldrh \rd, [GPC], #2
	.else
	ldr \rd, [GPC], #4
	.endif
	.endm
	.macro IMMS sz, rd		/* signed 16 or 32 bits */
	.if \sz == 16
	ldrsh \rd, [GPC], #2
	.else
	ldr \rd, [GPC], #4
	.endif
	.endm
	.macro LDH sz, rv, rp		/* from / to a host address */
	.if \sz == 8
	ldrb \rv, [\rp]
	.elseif \sz == 16
	ldrh \rv, [\rp]
	.else
	ldr \rv, [\rp]
	.endif
	.endm
	.macro STH sz, rv, rp
	.if \sz == 8
	strb \rv, [\rp]
	.elseif \sz == 16
	strh \rv, [\rp]
	.else
	str \rv, [\rp]
	.endif
	.endm
/* register numbers out of the modrm byte in r0. For 8 bits the "index" is the byte offset: AL CL DL BL AH CH DH BH */
	.macro REGIDX sz, rd, t
	.if \sz == 8
	ubfx \rd, r0, #3, #2
	ubfx \t, r0, #5, #1
	orr \rd, \t, \rd, lsl #2
	.else
	ubfx \rd, r0, #3, #3
	.endif
	.endm
	.macro RMIDX sz, rd, t
	.if \sz == 8
	and \rd, r0, #3
	ubfx \t, r0, #2, #1
	orr \rd, \t, \rd, lsl #2
	.else
	and \rd, r0, #7
	.endif
	.endm
	.macro LDREG sz, rv, ri
	.if \sz == 8
	ldrb \rv, [CPU, \ri]
	.elseif \sz == 16
	ldrh \rv, [CPU, \ri, lsl #2]
	.else
	ldr \rv, [CPU, \ri, lsl #2]
	.endif
	.endm
	.macro STREG sz, rv, ri
	.if \sz == 8
	strb \rv, [CPU, \ri]
	.elseif \sz == 16
	strh \rv, [CPU, \ri, lsl #2]
	.else
	str \rv, [CPU, \ri, lsl #2]
	.endif
	.endm
	.macro REGPTR sz, rp, ri
	.if \sz == 8
	add \rp, CPU, \ri
	.else
	add \rp, CPU, \ri, lsl #2
	.endif
	.endm

/* ---- memory operands ----
 * EA: r0 = modrm (below C0), GPC behind it. Leaves r1 = offset, r2 = segment, GPC behind the address bytes.
 * Changes r3, r12, lr; keeps r0.
 * EARD, EAWP: the same and the operand itself: r1 = its value / its host address, writable; change r2 and nothing more. The address
 * routine has done the translation: see "address routines". */
	.macro EA
	ldr r12, [CPU, #C_ea_tab]
	add r12, r12, #1536
	ldr r12, [r12, r0, lsl #2]
	blx r12
	.endm
	.macro EARD sz
	ldr r12, [CPU, #C_ea_tab]
	ldr r12, [r12, r0, lsl #2]
	blx r12
	LDH \sz, r1, r1
	.endm
	.macro EAWP sz
	ldr r12, [CPU, #C_ea_tabw]
	ldr r12, [r12, r0, lsl #2]
	blx r12
	.endm
/* cpu->ea_tab, ea_tabw from dasz in \d. Changes \t, \u */
	.if (C_ea32 != C_ea16 + 4) || (C_ea_tabw != C_ea_tab + 4)
	.error "EASET"
	.endif
	.macro EASET d, t, u
	add \t, CPU, \d, lsr #3
	ldr \t, [\t, #C_ea16]
	add \u, \t, #768
	strd \t, \u, [CPU, #C_ea_tab]
	.endm
/* RDMEM: r1 = offset, r2 = segment -> r1 = value. WPTR: -> r1 = host address, writable. Change r2, r3, r12. */
	.if (S_RTOP != S_BASE + 4) || (T_ADD != T_WTAG + 4)
	.error "RDSEG and WPTR load these pairs with one LDRD"
	.endif
	.macro TLBIDX sz, tag		/* r3 = linear address -> r2 = TLB entry, r12 = address of the last byte */
	ldr r2, [CPU, #C_tlb]
	ubfx r1, r3, #12, #TLB_BITS
	add r2, r2, r1, lsl #T_SHIFT
	.if \sz == 8
	mov r12, r3
	.else
	add r12, r3, #(\sz / 8 - 1)
	.endif
	.endm
	.macro RDMEM sz
	ldrd r12, r3, [r2, #S_BASE]	/* base, rtop */
	cmp r1, r3
	bhs.w redo
	add r3, r12, r1
	TLBIDX \sz, T_RTAG
	ldr r1, [r2, #T_RTAG]
	cmp r1, r12, lsr #12
	bne.w miss_rd
	ldr r2, [r2, #T_ADD]
	.if \sz == 8
	ldrb r1, [r2, r3]
	.elseif \sz == 16
	ldrh r1, [r2, r3]
	.else
	ldr r1, [r2, r3]
	.endif
	.endm
	.macro WPTR sz
	ldr r3, [r2, #S_WTOP]
	ldr r12, [r2, #S_BASE]
	cmp r1, r3
	bhs.w redo
	add r3, r12, r1
	TLBIDX \sz, T_WTAG
	ldrd r1, r2, [r2, #T_WTAG]	/* wtag, add */
	cmp r1, r12, lsr #12
	bne.w miss_wr
	add r1, r2, r3
	.endm

/* ---- arithmetic: r1 = a, r2 = b (zero-extended) -> r1 = result (not cut to size), flags. Change r2, r3 only. ---- */
	.macro AUXLOW sz		/* r3 = a ^ b ^ r of an 8- or 16-bit operation */
	lsl FAUX, r3, #(31 - \sz)
	and r3, r3, #0x10
	orr FAUX, FAUX, r3
	SXT \sz, FRES, r1
	.endm
	.macro AUX32 inv		/* r3 = a ^ b ^ r, ARM carry from the operation; inv: it was a subtraction */
	rrx FAUX, r3
	.if \inv
	eor FAUX, FAUX, #0x80000000
	.endif
	and FAUX, FAUX, #0xc0000000
	and r3, r3, #0x10
	orr FAUX, FAUX, r3
	mov FRES, r1
	.endm
	.macro OP_ADD sz
	eor r3, r1, r2
	.if \sz == 32
	adds r1, r1, r2
	eor r3, r3, r1
	AUX32 0
	.else
	add r1, r1, r2
	eor r3, r3, r1
	AUXLOW \sz
	.endif
	.endm
	.macro OP_ADC sz
	eor r3, r1, r2
	.if \sz == 32
	lsls FAUX, FAUX, #1
	adcs r1, r1, r2
	eor r3, r3, r1
	AUX32 0
	.else
	add r1, r1, r2
	add r1, r1, FAUX, lsr #31
	eor r3, r3, r1
	AUXLOW \sz
	.endif
	.endm
	.macro OP_SUB sz
	eor r3, r1, r2
	.if \sz == 32
	subs r1, r1, r2
	eor r3, r3, r1
	AUX32 1
	.else
	sub r1, r1, r2
	eor r3, r3, r1
	AUXLOW \sz
	.endif
	.endm
	.macro OP_SBB sz
	eor r3, r1, r2
	.if \sz == 32
	mvn FAUX, FAUX
	lsls FAUX, FAUX, #1
	sbcs r1, r1, r2
	eor r3, r3, r1
	AUX32 1
	.else
	sub r1, r1, r2
	sub r1, r1, FAUX, lsr #31
	eor r3, r3, r1
	AUXLOW \sz
	.endif
	.endm
	.macro OP_CMP sz
	OP_SUB \sz
	.endm
	.macro LOGIC sz
	SXT \sz, FRES, r1
	mov FAUX, #0
	.endm
	.macro OP_AND sz
	and r1, r1, r2
	LOGIC \sz
	.endm
	.macro OP_OR sz
	orr r1, r1, r2
	LOGIC \sz
	.endm
	.macro OP_XOR sz
	eor r1, r1, r2
	LOGIC \sz
	.endm
	.macro OP_TEST sz
	OP_AND \sz
	.endm
/* r1 = a -> r1 = a +- 1; CF stays */
	.macro OP_INCDEC sz, dec
	mov r3, r1
	.if \dec
	sub r1, r1, #1
	.else
	add r1, r1, #1
	.endif
	eor r2, r3, r1
	and r2, r2, #0x10
	and FAUX, FAUX, #0x80000000
	orr FAUX, FAUX, FAUX, lsr #1
	.if \dec
	cmp r3, #(1 << (\sz - 1))
	.else
	cmp r1, #(1 << (\sz - 1))
	.endif
	it eq
	eoreq FAUX, FAUX, #0x40000000
	orr FAUX, FAUX, r2
	SXT \sz, FRES, r1
	.endm

/* ---- conditions: branch to \to if x86 condition number \cc holds. Changes r1. \to must be close ahead. ---- */
	.macro JCOND cc, to
	.if \cc == 0
	eors r1, FAUX, FAUX, lsl #1
	bmi \to
	.elseif \cc == 1
	eors r1, FAUX, FAUX, lsl #1
	bpl \to
	.elseif \cc == 2
	cmp FAUX, #0
	blt \to
	.elseif \cc == 3
	cmp FAUX, #0
	bge \to
	.elseif \cc == 4
	cbz FRES, \to
	.elseif \cc == 5
	cbnz FRES, \to
	.elseif \cc == 6
	cbz FRES, \to
	cmp FAUX, #0
	blt \to
	.elseif \cc == 7
	cbz FRES, 66f
	cmp FAUX, #0
	bge \to
66:
	.elseif \cc == 8
	eors r1, FRES, FAUX, lsl #30
	bmi \to
	.elseif \cc == 9
	eors r1, FRES, FAUX, lsl #30
	bpl \to
	.elseif \cc == 12
	eor r1, FRES, FAUX, lsl #30
	eor r1, r1, FAUX
	eors r1, r1, FAUX, lsl #1
	bmi \to
	.elseif \cc == 13
	eor r1, FRES, FAUX, lsl #30
	eor r1, r1, FAUX
	eors r1, r1, FAUX, lsl #1
	bpl \to
	.elseif \cc == 14
	cbz FRES, \to
	eor r1, FRES, FAUX, lsl #30
	eor r1, r1, FAUX
	eors r1, r1, FAUX, lsl #1
	bmi \to
	.elseif \cc == 15
	cbz FRES, 66f
	eor r1, FRES, FAUX, lsl #30
	eor r1, r1, FAUX
	eors r1, r1, FAUX, lsl #1
	bpl \to
66:
	.endif
	.endm

/* ---- jumps ---- */
	.macro JREL		/* r0 = signed distance from GPC */
	add r1, GPC, r0
	ldrd r2, r3, [CPU, #C_page]
	subs r2, r1, r2
	cmp r2, r3
	bhs.w jrel_out
	mov GPC, r1
	NEXT
	.endm
	.macro JABS		/* r0 = new EIP */
	ldr r2, [CPU, #C_pcbase]
	add r1, r2, r0
	ldrd r2, r3, [CPU, #C_page]
	subs r2, r1, r2
	cmp r2, r3
	bhs.w jabs_out
	mov GPC, r1
	NEXT
	.endm

/* ---- stack ----
 * SPUSH: r0 = value; \sz = how far SP moves, \dsz = bits written. Changes r1-r3, r12, lr.
 * POPX: r1 = value read at SS:[register at offset \src], then SP = that address + \sz/8 (+ r0 if \extra).
 * Keeps r0. Changes r1-r3, r12, lr.
 * Both first try the page of the last push (cpu->stk_*, see vnb386.h): no segment and no TLB lookup then. */
	.if S_WN != S_WO + 4
	.error "wo and wn are loaded with one LDRD"
	.endif
#define C_stk_off	(C_SEG_SS + S_WO)
#define C_stk_room	(C_SEG_SS + S_WN)
#define C_stk_host	(C_SEG_SS + S_WH)	/* + the offset */
	.macro STX sz, rv, rb, ri
	.if \sz == 8
	strb \rv, [\rb, \ri]
	.elseif \sz == 16
	strh \rv, [\rb, \ri]
	.else
	str \rv, [\rb, \ri]
	.endif
	.endm
	.macro SPUSH sz, dsz=0
	ldr r3, [CPU, #C_spm]
	ldr lr, [CPU, #R_SP]
	ldrd r2, r12, [CPU, #C_stk_off]
	sub r1, lr, #(\sz / 8)
	and r1, r1, r3			/* where it goes */
	sub r2, r1, r2
	cmp r2, r12
	bhs.w 87f
	ldr r12, [CPU, #C_stk_host]
	.if \dsz
	STX \dsz, r0, r12, r1
	.else
	STX \sz, r0, r12, r1
	.endif
86:	bic lr, lr, r3			/* 32-bit stack: all of ESP; else its low half */
	orr lr, lr, r1
	str lr, [CPU, #R_SP]
	.subsection 1
87:	mov lr, r1			/* not the page of the last push: the full way, and remember this page */
	add r2, CPU, #C_SEG_SS
	.if \dsz
	WPTR \dsz
	STH \dsz, r0, r1
	.else
	WPTR \sz
	STH \sz, r0, r1
	.endif
	ubfx r2, r3, #0, #12		/* r3 = linear address, r1 = host address */
	sub r12, lr, r2
	sub r2, r1, lr
	movw r3, #4093
	str r12, [CPU, #C_stk_off]
	str r3, [CPU, #C_stk_room]
	str r2, [CPU, #C_stk_host]
	mov r1, lr
	ldr r3, [CPU, #C_spm]
	ldr lr, [CPU, #R_SP]
	b.w 86b
	.previous
	.endm
	.macro POPX sz, src=R_SP, extra=0
	ldr r3, [CPU, #C_spm]
	ldr r1, [CPU, #\src]
	ldrd r2, r12, [CPU, #C_stk_off]
	and r1, r1, r3
	add lr, r1, #(\sz / 8)
	sub r2, r1, r2
	cmp r2, r12
	bhs.w 87f
	ldr r12, [CPU, #C_stk_host]
	.if \sz == 16
	ldrh r1, [r12, r1]
	.else
	ldr r1, [r12, r1]
	.endif
86:
	.if \extra
	add lr, lr, r0
	.endif
	adds r3, r3, #1
	ite eq
	streq lr, [CPU, #R_SP]
	strhne lr, [CPU, #R_SP]
	.subsection 1
87:	add r2, CPU, #C_SEG_SS
	RDMEM \sz
	ldr r3, [CPU, #C_spm]
	b.w 86b
	.previous
	.endm

	.macro CSYNC			/* what C must find in cpu before it may raise a fault */
	str FRES, [CPU, #C_res]
	str FAUX, [CPU, #C_aux]
	str CNT, [CPU, #C_left]
	str GP0, [CPU, #C_pc0]
	.endm
	.macro FARSET			/* cpu->next_ip = EIP at GPC */
	ldr r12, [CPU, #C_pcbase]
	sub r12, GPC, r12
	str r12, [CPU, #C_next_ip]
	.endm
/* CF = bit 0 of \r (changed); OF stays */
	.macro SETCF r
	and \r, \r, #1
	eor \r, \r, FAUX, lsr #31
	cmp \r, #0
	it ne
	eorne FAUX, FAUX, #0xc0000000
	.endm

/* get_arith(): rd = the six flags as bits; changes t, u */
	.macro GETARITH rd, t, u
	lsr \rd, FAUX, #31
	and \t, FAUX, #0x10
	orr \rd, \rd, \t
	cmp FRES, #0
	it eq
	orreq \rd, \rd, #0x40
	eor \t, FRES, FAUX, lsl #30
	lsr \t, \t, #31
	orr \rd, \rd, \t, lsl #7
	eor \t, FAUX, FAUX, lsl #1
	lsr \t, \t, #31
	orr \rd, \rd, \t, lsl #11
	PARITY \t, \u
	orr \rd, \rd, \t, lsl #2
	.endm
	.macro PARITY t, u		/* t = PF */
	eor \u, FRES, FRES, lsr #4
	and \u, \u, #15
	movw \t, #0x9669
	lsr \t, \t, \u
	eor \t, \t, FAUX
	and \t, \t, #1
	.endm
/* set_arith(): FRES, FAUX from the bits in f; changes t, u */
	.macro SETARITH f, t, u
	ubfx \t, \f, #6, #1
	ubfx \u, \f, #2, #1
	eor FRES, \t, #1
	eor FAUX, \t, \u
	ubfx \u, \f, #7, #1
	orr FAUX, FAUX, \u, lsl #1
	and \u, \f, #0x10
	orr FAUX, FAUX, \u
	orr FAUX, FAUX, \f, lsl #31
	eor \u, \f, \f, lsr #11
	and \u, \u, #1
	orr FAUX, FAUX, \u, lsl #30
	.endm
/* set_zf(), the other five as they are. Change r2, r3 */
	.macro ZF0
	cmp FRES, #0
	itt eq
	moveq FRES, #1
	eoreq FAUX, FAUX, #1
	.endm
	.macro ZF1
	cbz FRES, 65f
	PARITY r2, r3
	eor r3, FRES, FAUX, lsl #30
	lsr r3, r3, #31
	eor r2, r2, #1
	bic FAUX, FAUX, #3
	orr FAUX, FAUX, r2
	orr FAUX, FAUX, r3, lsl #1
	movs FRES, #0
65:
	.endm

	.section .text.vnb386_fast, "ax", %progbits
	.balign 4

/* ================================================================== the frame */
	.global vnb386_run
	.thumb_func
vnb386_run:
	push {r3-r11, lr}
	mov CPU, r0
	mov r1, #-1
	str r1, [CPU, #C_miss_at]
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	ldr CNT, [CPU, #C_left]
/* cpu->next_ip is the next instruction: let C find its bytes (code_at), or end the slice */
enter:
#ifdef VNB386_ASM_STATS
	ldr r1, =vnb386_stats
	ldr r3, [r1, #2048]
	adds r3, r3, #1
	str r3, [r1, #2048]
#endif
	str FRES, [CPU, #C_res]
	str FAUX, [CPU, #C_aux]
	str CNT, [CPU, #C_left]
	mov r0, CPU
	bl vnb386_enter
	cbz r0, leave
	mov GPC, r0
	mov GP0, r0
	ldr CNT, [CPU, #C_left]
	ldr r1, [CPU, #C_dasz]
	ldr TAB, =optab16
	add TAB, TAB, r1, lsl #5
	EASET r1, r2, r3
	ldr LIM, [CPU, #C_lim]
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
leave:
	pop {r3-r11, pc}

/* GPC is at or behind LIM. LIM is cpu->lim: the safe part of the page has ended. Or a prefix has set it: 0 = only the
 * operand size was changed, 1 = only the segment, 2 = address size, REP or several: that instruction has ended and the
 * defaults return. (A cpu->lim of NULL passes as 0 and then ends at to_enter.) */
	.if C_segS != C_segD + 4
	.error "segD and segS are stored with one STRD"
	.endif
	H boundary
	cmp LIM, #1
	bne 5f
	add r2, CPU, #C_SEG_DS		/* after a segment prefix, the most usual one */
	add r3, CPU, #C_SEG_SS
	ldr LIM, [CPU, #C_lim]
	strd r2, r3, [CPU, #C_segD]
	cmp GPC, LIM
	bhs to_enter
	subs CNT, CNT, #1
	bmi slice_end
	mov GP0, GPC
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
5:	blo bnd_light
	cmp LIM, #2
	bhi to_enter
bnd_full:
	add r2, CPU, #C_SEG_DS
	add r3, CPU, #C_SEG_SS
	strd r2, r3, [CPU, #C_segD]
	ldr r1, [CPU, #C_dasz]
	movs r3, #0
	str r3, [CPU, #C_rep]
	str r1, [CPU, #C_asz]
	EASET r1, r2, r3
bnd_light:
	ldr r1, [CPU, #C_dasz]
	ldr TAB, =optab16
	ldr LIM, [CPU, #C_lim]
	add TAB, TAB, r1, lsl #5
	cmp GPC, LIM
	bhs to_enter
	subs CNT, CNT, #1
	bmi slice_end
	mov GP0, GPC
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	H slice_end
	adds CNT, CNT, #1
to_enter:
	ldr r1, [CPU, #C_pcbase]
	subs r1, GPC, r1
	str r1, [CPU, #C_next_ip]
	b enter

/* RDMEM, WPTR: the page of r3 (linear; r12 = the access's last byte) is not in the TLB. If it can be brought in without a fault, the
 * instruction starts again (its handler has changed nothing yet, and prefixes set their fields to fixed values); else the C loop */
	.if (L2_SIZE != 16) || (C_l2 > 4000)
	.error "miss_rd indexes cpu->l2[] in steps of 16"
	.endif
	.macro L2IDX rd, pn		/* L2I() of vnb386.h, as an address less C_l2 */
	eor \rd, \pn, \pn, lsr #8
	eor \rd, \rd, \pn, lsr #12
	ubfx \rd, \rd, #0, #L2_BITS
	add \rd, CPU, \rd, lsl #4
	.endm
/* The page of r3 (linear address), for writing if r2: from the second level, from the page tables, or by C. Then the running instruction
 * starts again; code = 1: the jump to cpu->next_ip goes on. Not without a fault, or not plain RAM: \fail */
	.macro TLBMISS fail, code
	lsr r0, r3, #12			/* in the second level? Then the two entries change places */
	L2IDX r12, r0
	ldr r1, [CPU, #C_l2key]
	ldr lr, [r12, #C_l2]
	cmp lr, r0
	bne 6f
	ldr lr, [r12, #(C_l2 + 12)]
	cmp lr, r1
	bne 6f
	ldr lr, [r12, #(C_l2 + 4)]	/* wtag */
	cbz r2, 2f
	cmp lr, r0
	bne 5f
2:	ldr r1, [r12, #(C_l2 + 8)]	/* add */
	ldr r12, [CPU, #C_tlb]
	ubfx r2, r0, #0, #TLB_BITS
	add r12, r12, r2, lsl #T_SHIFT
	ldr r2, [r12, #T_RTAG]
	tst r2, #0x100000		/* the old one is empty or a device's: C knows what to do */
	bne 4f
	str r0, [r12, #T_RTAG]
	ldrd r3, r0, [r12, #T_WTAG]
	strd lr, r1, [r12, #T_WTAG]
	L2IDX r1, r2
	str r2, [r1, #C_l2]
	str r3, [r1, #(C_l2 + 4)]
	str r0, [r1, #(C_l2 + 8)]
	ldr r2, [CPU, #C_l2key]
	str r2, [r1, #(C_l2 + 12)]
	b 3f
4:	lsl r3, r0, #12
	cmp lr, r0			/* (a write was wanted, or does no harm to ask for: the entry has its write tag) */
	ite eq
	moveq r2, #1
	movne r2, #0
5:	mov r1, r3
	mov r0, CPU
	bl vnb386_h_miss
	cmp r0, #0
	beq.w \fail
3:
	.if \code
	ldr r0, [CPU, #C_next_ip]
	b.w jabs_out
	.else
	add GPC, GP0, #1
	ldrb r0, [GP0]
	ldr pc, [TAB, r0, lsl #2]
	.endif
/* Not in the second level: the page tables, when nothing has to be written there (accessed, and for a write dirty, are set) and all is plain
 * RAM. As tlb_fill_(). r0 = page number, r2 = write, r3 = linear address; GPC is free here. */
6:	ldr r12, [CPU, #C_pd]
	lsr r1, r3, #22
	cmp r12, #0
	beq 5b
	ldr r1, [r12, r1, lsl #2]	/* directory entry */
	ldr GPC, [CPU, #C_ram_end]
	and lr, r1, #0x21
	cmp lr, #0x21
	bne 5b
	bfc r1, #5, #7			/* (bits 0-4 stay: rights) */
	bic lr, r1, #31
	cmp lr, GPC
	bhs 5b
	sub r12, lr, #0xa0000
	cmp r12, #0x20000
	blo 5b
	ldr r12, [CPU, #C_mem]
	add lr, lr, r12
	ubfx r12, r0, #0, #10
	ldr r12, [lr, r12, lsl #2]	/* table entry */
	movs lr, #0x21
	cmp r2, #0
	it ne
	movne lr, #0x61
	bics lr, lr, r12
	bne 5b
	and r1, r1, r12			/* rights of both */
	ldr lr, [CPU, #C_l2key]
	lsls lr, lr, #31
	beq 7f
	tst r1, #4			/* user */
	beq 5b
	cbz r2, 8f
	tst r1, #2
	beq 5b
	b 8f
7:	ldr lr, [CPU, #C_cr0]		/* supervisor: may write anywhere, but for CR0.WP */
	tst lr, #0x10000
	bne 5b
	orr r1, r1, #2
8:	and r1, r1, r12, lsr #5		/* bit 1 = writable and dirty: the write tag too */
	lsr r12, r12, #12
	cmp GPC, r12, lsl #12
	bls 5b
	lsl r12, r12, #12
	sub lr, r12, #0xa0000
	cmp lr, #0x20000
	blo 5b
	ldr lr, [CPU, #C_hole_pa]	/* vnb386_hole(): nothing there, the C way answers (a length of 0: never) */
	ldr GPC, [CPU, #C_hole_len]
	sub lr, r12, lr
	cmp lr, GPC
	blo 5b
	ldr lr, [CPU, #C_mem]
	add r12, r12, lr
	sub r12, r12, r0, lsl #12	/* add */
	tst r1, #2
	ite ne
	movne r1, r0			/* wtag */
	moveq r1, #-1
	ldr lr, [CPU, #C_tlb]
	ubfx r2, r0, #0, #TLB_BITS
	add lr, lr, r2, lsl #T_SHIFT
	ldr GPC, [lr, #T_RTAG]		/* the entry until now */
	str r0, [lr, #T_RTAG]
	tst GPC, #0x100000
	bne 9f
	cmp GPC, r0
	beq 10f
	L2IDX r2, GPC			/* goes to the second level */
	str GPC, [r2, #C_l2]
	ldrd r3, r0, [lr, #T_WTAG]
	strd r1, r12, [lr, #T_WTAG]
	str r3, [r2, #(C_l2 + 4)]
	ldr r3, [CPU, #C_l2key]
	str r0, [r2, #(C_l2 + 8)]
	str r3, [r2, #(C_l2 + 12)]
	b 3b
9:	strd r1, r12, [lr, #T_WTAG]	/* was empty: note that it no longer is */
	ldr r3, [CPU, #C_l2key]
	and r3, r3, #1
	add r2, r2, r3, lsl #TLB_BITS
	lsr r3, r2, #5
	add r3, CPU, r3, lsl #2
	and r2, r2, #31
	movs r0, #1
	lsls r0, r0, r2
	ldr r2, [r3, #C_tlbmap]
	orrs r2, r2, r0
	str r2, [r3, #C_tlbmap]
	b 3b
10:	strd r1, r12, [lr, #T_WTAG]	/* the same page, now for writing */
	b 3b
	.endm
	H miss_wr
	movs r2, #1
	b 1f
	H miss_rd
	movs r2, #0
1:	eor r1, r1, r3, lsr #12		/* r1 = the entry's tag: a device's page (TAG_SLOW)? */
	cmp r1, #0x100000
	beq device
	ldr lr, [CPU, #C_miss_at]
	cmp lr, CNT			/* the same instruction's second miss: its two pages may want the same entry, and throw each */
	beq redo			/* other out for ever. C needs only one at a time. (An access across a page end ends here too) */
	str CNT, [CPU, #C_miss_at]
	TLBMISS redo, 0
miss_code:
	TLBMISS enter, 1

/* MOV to and from a device's memory (video memory), without the C loop: opcodes 88 to 8B, at most one segment prefix. r0 = modrm, r3 = linear address, GPC
 * behind the instruction; the page's entry is in the TLB. (r2 does not tell reads from writes: real mode asks for both by the write tag, ea_far. POP m comes with
 * its value in r0, but goes to C.) Bytes written inside cpu->win are written here (memwin.h),
 * the rest is one call. Nothing in it can fault. Everything else goes to the C loop, as an access across a page end does. */
	.if (W_PA != 0) || (CB_MR32 >= 4096 - C_cb)
	.error "device: cpu->win, cpu->cb"
	.endif
	H device
	ldr r1, [CPU, #C_tlb]
	ubfx r12, r3, #12, #TLB_BITS
	add r1, r1, r12, lsl #T_SHIFT
	ldr r12, [r1, #T_ADD]
	ldrb r1, [GP0]
	and lr, r1, #0xe7
	cmp lr, #0x26			/* one segment prefix (26, 2E, 36, 3E) */
	it eq
	ldrbeq r1, [GP0, #1]
	add r12, r12, r3		/* physical address */
	sub lr, r12, #0xa0000
	cmp lr, #0x20000
	bhs.w redo			/* not video memory: beyond RAM, or a hole */
	sub r2, r1, #0x88
	cmp r2, #3
	bhi.w redo
	lsls r2, r2, #31		/* C = bit 1: a read; Z: not a word */
	bcs.w 5f
	bne 3f
	REGIDX 8, r1, r2
	LDREG 8, r1, r1
	ldr r3, [CPU, #C_win]
	cbz r3, 2f
	ldrd r0, r2, [r3, #W_PA]	/* pa, len */
	sub r0, r12, r0
	cmp r0, r2
	bhs 2f
	ldrb r2, [r3, #W_DSHIFT]
	ldr r12, [r3, #W_DIRTY]
	lsr r2, r0, r2
	add r12, r12, r2
	ldrb r2, [r3, #W_SHIFT]
	lsls r0, r0, r2
	ldr r2, [r3, #W_HOST]
	ldrb r3, [r3, #W_SIZE]
	add r0, r0, r2
	cmp r3, #1
	bne 1f
	strb r1, [r0]
	strb r3, [r12]
	NEXT
1:	orr r1, r1, r1, lsl #8		/* the same byte on two planes, or four */
	orr r1, r1, r1, lsl #16
	cmp r3, #2
	ite eq
	strheq r1, [r0]
	strne r1, [r0]
	movs r3, #1
	strb r3, [r12]
	NEXT
2:	ldr r3, [CPU, #(C_cb + CB_MW8)]
	b 4f
3:	REGIDX 32, r1, r2
	ldr r2, [CPU, #C_dasz]
	ldr r1, [CPU, r1, lsl #2]
	mvn r0, r3			/* room in the page: 4095 - offset */
	ubfx r0, r0, #0, #12
	cbz r2, 31f
	cmp r0, #3
	blo redo
	ldr r3, [CPU, #(C_cb + CB_MW32)]
	b 4f
31:	cmp r0, #0
	beq.w redo
	uxth r1, r1
	ldr r3, [CPU, #(C_cb + CB_MW16)]
4:	cmp r3, #0			/* a machine without video memory */
	beq.w redo
4:	str CNT, [CPU, #C_left]		/* the clock is worked out from it */
	mov r2, r1
	mov r1, r12
	ldr r0, [CPU, #(C_cb + CB_IOMEM)]
	blx r3
	NEXT
5:	str r0, [CPU, #C_asm_v]
	cmp r1, #0x8a
	bne 6f
	str CNT, [CPU, #C_left]
	ldr r3, [CPU, #(C_cb + CB_MR8)]
	cmp r3, #0
	beq.w redo
	ldr r0, [CPU, #(C_cb + CB_IOMEM)]
	mov r1, r12
	blx r3
	mov r1, r0
	ldr r0, [CPU, #C_asm_v]
	REGIDX 8, r3, r2
	STREG 8, r1, r3
	NEXT
6:
	ldr r2, [CPU, #C_dasz]
	mvn r0, r3
	ubfx r0, r0, #0, #12
	cbz r2, 61f
	cmp r0, #3
	blo redo
	str CNT, [CPU, #C_left]
	ldr r3, [CPU, #(C_cb + CB_MR32)]
	cmp r3, #0
	beq.w redo
	ldr r0, [CPU, #(C_cb + CB_IOMEM)]
	mov r1, r12
	blx r3
	mov r1, r0
	ldr r0, [CPU, #C_asm_v]
	REGIDX 32, r3, r2
	STREG 32, r1, r3
	NEXT
61:	cmp r0, #0
	beq.w redo
	str CNT, [CPU, #C_left]
	ldr r3, [CPU, #(C_cb + CB_MR16)]
	cmp r3, #0
	beq.w redo
	ldr r0, [CPU, #(C_cb + CB_IOMEM)]
	mov r1, r12
	blx r3
	mov r1, r0
	ldr r0, [CPU, #C_asm_v]
	REGIDX 16, r3, r2
	STREG 16, r1, r3
	NEXT

/* the instruction at GP0 goes to the C loop */
	H redo
	str FRES, [CPU, #C_res]
	str FAUX, [CPU, #C_aux]
	str CNT, [CPU, #C_left]
	mov r0, CPU
	mov r1, GP0
	bl vnb386_one
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	ldr CNT, [CPU, #C_left]
	cmp r0, #0
	beq enter
	mov GPC, r0
	cmp LIM, #2			/* C has reset the prefix fields it knows; a 67 also changed ea_tab */
	bls bnd_full
	b bnd_light

/* a C helper has changed flags, left or lim: take them back and go on behind the instruction */
c_done:
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	ldr CNT, [CPU, #C_left]
	cmp LIM, #2
	bls bnd_full
	b bnd_light

/* after a far transfer done by C: cpu->next_ip is the target, CS may be another one */
far_done:
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	ldr CNT, [CPU, #C_left]
	ldr r1, [CPU, #C_fl]
	cmp LIM, #2
	bls.w enter
	tst r1, #0x100
	bne.w enter
	ldr r1, [CPU, #C_dasz]
	ldr r2, [CPU, #C_asz]
	ldr r0, [CPU, #C_next_ip]
	cmp r1, r2			/* no prefix is pending, so asz is the last code segment's default */
	beq jabs_out
	ldr TAB, =optab16
	str r1, [CPU, #C_asz]
	add TAB, TAB, r1, lsl #5
	EASET r1, r2, r3
	b jabs_out
	.ltorg
/* A near jump to another page: what vnb386_enter and code_at do, for the plain case (the target's page is in the TLB as
 * RAM, the instruction lies before the last 15 bytes of it, no single step, no prefix pending, the slice goes on).
 * Everything else goes to C as before. Must set exactly the fields code_at sets. */
jrel_out:			/* r1 = host address of a target outside the page (or EIP would wrap) */
	ldr r2, [CPU, #C_pcbase]
	ldr r3, [CPU, #C_eipm]
	subs r1, r1, r2
	and r0, r1, r3
/* (Single step: cpu->lim is NULL all the time then, so LIM is too small. Only a far transfer can set TF: far_done looks.) */
jabs_out:			/* r0 = EIP */
	cmp LIM, #2
	bls 9f
	cmp CNT, #1
	blt 9f
	ldr r1, [CPU, #C_cr0]
	cmp r1, #0
	bge.w jabs_real			/* paging off: code_at_real's large stretch of RAM */
	ldr r1, [CPU, #(C_SEG_CS + S_BASE)]
	ldr r3, [CPU, #C_tlb]
	add r1, r1, r0			/* linear address */
	ubfx r2, r1, #0, #12		/* offset in the page */
	ubfx lr, r1, #12, #TLB_BITS
	cmp r2, #4080
	bhi 9f
	add r3, r3, lr, lsl #T_SHIFT
	sub r12, r1, r2
	ldr lr, [r3, #T_RTAG]
	cmp lr, r1, lsr #12
	bne 8f
	ldr r3, [r3, #T_ADD]		/* (cp_la, cp_host: the page C looked up last, still right) */
	add r3, r3, r12
2:	ldr lr, [CPU, #C_eipm]
	add GPC, r3, r2
	addw LIM, r3, #4081
	sub r12, GPC, r0
	str LIM, [CPU, #C_lim]
	str r12, [CPU, #C_pcbase]
	adds lr, lr, #1
	bne 4f
	mov r12, #4096			/* 32-bit EIP: the whole page */
3:	strd r3, r12, [CPU, #C_page]
	subs CNT, CNT, #1
	mov GP0, GPC
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
4:	/* 16-bit EIP: only the part of the page where it does not wrap (lo, hi as in code_at) */
	cmp r0, #0x10000
	bhs 9f
	subs lr, r2, r0			/* lo = off - eip if eip < off, else 0 */
	it ls
	movls lr, #0
	rsb r12, r0, #0x10000		/* 0x10000 - eip */
	rsb r1, r2, #4096		/* 4096 - off */
	cmp r12, r1
	ite lo
	addlo r12, r12, r2		/* hi = off + 0x10000 - eip */
	movhs r12, #4096
	add r3, r3, lr			/* page = cp_host + lo */
	sub r12, r12, lr		/* pgsize = hi - lo */
	b 3b
8:	str r0, [CPU, #C_next_ip]	/* not in the TLB: bring it in and try again */
	mov r3, r1
	movs r2, #0
	b.w miss_code
9:	str r0, [CPU, #C_next_ip]
	b enter
/* Paging off: what code_at_real does. The code stretch is the 64 K of the code segment (when all of it is plain RAM)
 * and stays as it is while CS keeps its base. */
jabs_real:
	ldr r1, [CPU, #(C_SEG_CS + S_BASE)]
	ldr r2, [CPU, #C_mem]
	ldr r3, [CPU, #C_pcbase]
	add r2, r2, r1			/* host address of EIP 0 */
	cmp r2, r3
	bne 2f
	ldrd r3, r12, [CPU, #C_page]	/* the same segment as before: is the target inside the stretch? */
	add r2, r2, r0
	ldr LIM, [CPU, #C_lim]
	subs r3, r2, r3
	cmp r3, r12
	bhs 9f
	cmp r2, LIM
	bhs 9f
1:	mov GPC, r2
	str r0, [CPU, #C_ip]
	subs CNT, CNT, #1
	mov GP0, GPC
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
2:	ldr r3, [CPU, #C_eipm]		/* another segment: 16-bit EIP, and its 64 K all below A0000 or all in extended RAM */
	orr r3, r3, r0
	lsrs r3, r3, #16
	bne 9f
	ldr r3, [CPU, #C_low_max]
	cmp r1, r3
	bhs 3f
	ldr LIM, [CPU, #C_mem]
	add LIM, LIM, #0xa0000
	sub LIM, LIM, #15
	b 4f
3:	cmp r1, #0xc0000
	blo 9f
	ldr r3, [CPU, #C_ram_end]
	add r12, r1, #0x10000
	add r12, r12, #0x10
	cmp r12, r3
	bhs 9f
	ldr LIM, [CPU, #C_ram_lim]
4:	mov r3, #0x10000
	str LIM, [CPU, #C_lim]
	str r2, [CPU, #C_pcbase]
	strd r2, r3, [CPU, #C_page]
	add r2, r2, r0
	b 1b
9:	ldr LIM, [CPU, #C_lim]		/* (LIM may have been reloaded above) */
	str r0, [CPU, #C_next_ip]
	b enter

/* ---- prefixes ---- */
	.macro SEGPFX opc, seg
	H hb_\opc
	add r1, CPU, #\seg
	str r1, [CPU, #C_segD]
	str r1, [CPU, #C_segS]
	cmp LIM, #2			/* the only prefix so far? */
	ite hi
	movhi LIM, #1
	movls LIM, #2
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	.endm
	SEGPFX 26, C_SEG_ES
	SEGPFX 2e, C_SEG_CS
	SEGPFX 36, C_SEG_SS
	SEGPFX 3e, C_SEG_DS
	SEGPFX 64, C_SEG_FS
	SEGPFX 65, C_SEG_GS
	H hb_66
	ldr r1, [CPU, #C_dasz]
	ldr TAB, =optab32
	cmp LIM, #2
	ite hi
	movhi LIM, #0
	movls LIM, #2
	sub TAB, TAB, r1, lsl #5
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	H hb_0f
	ldrb r0, [GPC], #1
	add r1, TAB, #2048
	ldr pc, [r1, r0, lsl #2]
	H hb_67
	ldr r1, [CPU, #C_dasz]
	eor r1, r1, #32
	str r1, [CPU, #C_asz]
	EASET r1, r2, r3
	mov LIM, #2
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	H hb_f2
	movs r1, #2
	b 1f
	H hb_f3
	movs r1, #1
1:	str r1, [CPU, #C_rep]
	mov LIM, #2
	H hb_f0
	ldrb r0, [GPC], #1
	ldr pc, [TAB, r0, lsl #2]
	.ltorg

/* ================================================================== address routines
 * Three kinds: o: r1 = offset, r2 = segment. r, w: r1 = host address for reading / writing up to four bytes; not at hand: miss_rd,
 * miss_wr or redo, and the instruction starts again or C runs it. All keep r0 and change r1-r3, r12, lr.
 * pr, pw look into the TLB (pages, and protected mode); SS-based ones first into the page of the last push. The tag is compared for four
 * bytes: a smaller operand in the last three bytes of a page goes to C for nothing, which costs less than telling the size.
 * rr is for real mode, 16-bit addresses: the segment has the host address of its offset 0 (hb), if all of it is low RAM. Reading and
 * writing are the same there. */
	.macro TLBTAIL kind		/* r1 = offset, r2 = segment -> r1 = host address, return */
	.ifc \kind, pr
	ldrd r12, r3, [r2, #S_BASE]	/* base, rtop */
	.else
	ldr r3, [r2, #S_WTOP]
	ldr r12, [r2, #S_BASE]
	.endif
	cmp r1, r3
	bhs.w redo
	ldr r2, [CPU, #C_tlb]
	add r3, r12, r1
	ubfx r1, r3, #12, #TLB_BITS
	add r12, r3, #3
	add r2, r2, r1, lsl #T_SHIFT
	.ifc \kind, pr
	ldr r1, [r2, #T_RTAG]
	cmp r1, r12, lsr #12
	bne.w miss_rd
	ldr r2, [r2, #T_ADD]
	.else
	ldrd r1, r2, [r2, #T_WTAG]
	cmp r1, r12, lsr #12
	bne.w miss_wr
	.endif
	add r1, r2, r3
	bx lr
	.endm
	.macro EATAIL kind, stk
	.ifc \kind, o
	bx lr
	.else
	.ifc \kind, rr
	ldr r3, [r2, #S_HB]
	cbz r3, 1f
	add r1, r1, r3
	bx lr
1:	b.w ea_far
	.else
	.if \stk
	ldrd r3, r12, [r2, #S_WO]	/* (wn = 0 in any other segment that a prefix may have brought) */
	sub r3, r1, r3
	cmp r3, r12
	bhs 1f
	ldr r12, [r2, #S_WH]
	add r1, r1, r12
	bx lr
1:
	.endif
	TLBTAIL \kind
	.endif
	.endif
	.endm
	H ea_far			/* real mode, no hb: worked out here for CS, else the segment is not all in low RAM */
	ldr r12, [r2, #S_BASE]
	ldr r3, [CPU, #C_low_max]
	cmp r12, r3
	bhs 2f
	ldr r3, [CPU, #C_mem]
	add r3, r3, r12
	str r3, [r2, #S_HB]
	add r1, r1, r3
	bx lr
2:	TLBTAIL pw			/* (no paging in real mode: a write tag is always given) */

	.macro EA16 kind, mod, rm, a, b, seg
	H e\kind\()16_\mod\()_\rm
	ldrh r1, [CPU, #\a]
	ldr r2, [CPU, #\seg]
	.if \b >= 0
	ldrh r3, [CPU, #\b]
	add r1, r1, r3
	.endif
	.if \mod == 1
	ldrsb r3, [GPC], #1
	add r1, r1, r3
	.elseif \mod == 2
	ldrh r3, [GPC], #2
	add r1, r1, r3
	.endif
	.ifc \kind, rr
	ldr r3, [r2, #S_HB]
	cbz r3, 1f
	uxtah r1, r3, r1
	bx lr
1:	uxth r1, r1
	b.w ea_far
	.else
	.if (\mod != 0) || (\b >= 0)
	uxth r1, r1
	.endif
	EATAIL \kind, (\seg == C_segS)
	.endif
	.endm
	.macro EA32 kind, mod, rm
	H e\kind\()32_\mod\()_\rm
	.if (\mod == 0) && (\rm == 5)
	ldr r1, [GPC], #4
	ldr r2, [CPU, #C_segD]
	.else
	ldr r1, [CPU, #(4 * \rm)]
	.if \mod == 1
	ldrsb r3, [GPC], #1
	add r1, r1, r3
	.elseif \mod == 2
	ldr r3, [GPC], #4
	add r1, r1, r3
	.endif
	.if \rm == 5
	ldr r2, [CPU, #C_segS]
	.else
	ldr r2, [CPU, #C_segD]
	.endif
	.endif
	EATAIL \kind, ((\rm == 5) && (\mod != 0))
	.endm
	.macro EA32SIB kind, mod
	H e\kind\()32_\mod\()_4
	ldrb r3, [GPC], #1
	ldr r2, [CPU, #C_segD]
	and r12, r3, #7
	.if \mod == 0
	cmp r12, #5
	bne 1f
	ldr r1, [GPC], #4
	b 2f
	.endif
1:	ldr r1, [CPU, r12, lsl #2]
	and r12, r12, #6
	cmp r12, #4
	it eq
	ldreq r2, [CPU, #C_segS]
2:	ubfx r12, r3, #3, #3
	cmp r12, #4
	beq 3f
	ldr r12, [CPU, r12, lsl #2]
	lsrs r3, r3, #6
	lsl r12, r12, r3
	add r1, r1, r12
3:
	.if \mod == 1
	ldrsb r3, [GPC], #1
	add r1, r1, r3
	.elseif \mod == 2
	ldr r3, [GPC], #4
	add r1, r1, r3
	.endif
	EATAIL \kind, 0
	.endm
	.irp kind, o, pr, pw, rr
	.irp mod, 0, 1, 2
	EA16 \kind, \mod, 0, R_BX, R_SI, C_segD
	EA16 \kind, \mod, 1, R_BX, R_DI, C_segD
	EA16 \kind, \mod, 2, R_BP, R_SI, C_segS
	EA16 \kind, \mod, 3, R_BP, R_DI, C_segS
	EA16 \kind, \mod, 4, R_SI, -1, C_segD
	EA16 \kind, \mod, 5, R_DI, -1, C_segD
	EA16 \kind, \mod, 7, R_BX, -1, C_segD
	.endr
	EA16 \kind, 1, 6, R_BP, -1, C_segS
	EA16 \kind, 2, 6, R_BP, -1, C_segS
	H e\kind\()16_0_6
	ldrh r1, [GPC], #2
	ldr r2, [CPU, #C_segD]
	EATAIL \kind, 0
	.endr
	.irp kind, o, pr, pw
	.irp mod, 0, 1, 2
	.irp rm, 0, 1, 2, 3, 5, 6, 7
	EA32 \kind, \mod, \rm
	.endr
	EA32SIB \kind, \mod
	.endr
	.endr

/* ================================================================== handlers */
/* ---- ADD OR ADC SBB AND SUB XOR CMP, TEST: r/m with register, accumulator with immediate ---- */
	.macro ALU_TAIL_EG op, sz	/* lr = address of the r/m operand */
	REGIDX \sz, r3, r2
	LDREG \sz, r2, r3
	LDH \sz, r1, lr
	OP_\op \sz
	STH \sz, r1, lr
	NEXT
	.endm
	.macro ALU_EG pfx, opc, op, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	mov lr, r1
	ALU_TAIL_EG \op, \sz
1:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
	ALU_TAIL_EG \op, \sz
	.endm
	.macro ALU_TAIL_GE op, sz, store	/* r2 = the r/m operand */
	REGIDX \sz, r12, r3
	LDREG \sz, r1, r12
	OP_\op \sz
	.if \store
	STREG \sz, r1, r12
	.endif
	NEXT
	.endm
	.macro ALU_GE pfx, opc, op, sz, store=1
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	mov r2, r1
	ALU_TAIL_GE \op, \sz, \store
1:	RMIDX \sz, r3, r2
	LDREG \sz, r2, r3
	ALU_TAIL_GE \op, \sz, \store
	.endm
	.macro ALU_TAIL_CMPEG sz	/* r1 = the r/m operand */
	REGIDX \sz, r3, r2
	LDREG \sz, r2, r3
	OP_CMP \sz
	NEXT
	.endm
	.macro CMP_EG pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	ALU_TAIL_CMPEG \sz
1:	RMIDX \sz, r3, r2
	LDREG \sz, r1, r3
	ALU_TAIL_CMPEG \sz
	.endm
	.macro ALU_AI pfx, opc, op, sz, store=1
	H \pfx\()_\opc
	IMM \sz, r2
	LDH \sz, r1, CPU
	OP_\op \sz
	.if \store
	STH \sz, r1, CPU
	.endif
	NEXT
	.endm
	.macro ALU_ROW o0, o1, o2, o3, o4, o5, op
	ALU_EG hb, \o0, \op, 8
	ALU_GE hb, \o2, \op, 8
	ALU_AI hb, \o4, \op, 8
	.irp sz, 16, 32
	ALU_EG h\sz, \o1, \op, \sz
	ALU_GE h\sz, \o3, \op, \sz
	ALU_AI h\sz, \o5, \op, \sz
	.endr
	.endm
	ALU_ROW 00, 01, 02, 03, 04, 05, ADD
	ALU_ROW 08, 09, 0a, 0b, 0c, 0d, OR
	ALU_ROW 10, 11, 12, 13, 14, 15, ADC
	ALU_ROW 18, 19, 1a, 1b, 1c, 1d, SBB
	ALU_ROW 20, 21, 22, 23, 24, 25, AND
	ALU_ROW 28, 29, 2a, 2b, 2c, 2d, SUB
	ALU_ROW 30, 31, 32, 33, 34, 35, XOR
	CMP_EG hb, 38, 8
	ALU_GE hb, 3a, CMP, 8, 0
	ALU_AI hb, 3c, CMP, 8, 0
	ALU_GE hb, 84, TEST, 8, 0
	ALU_AI hb, a8, TEST, 8, 0
	.irp sz, 16, 32
	CMP_EG h\sz, 39, \sz
	ALU_GE h\sz, 3b, CMP, \sz, 0
	ALU_AI h\sz, 3d, CMP, \sz, 0
	ALU_GE h\sz, 85, TEST, \sz, 0
	ALU_AI h\sz, a9, TEST, \sz, 0
	.endr

/* ---- 80 81 83: r/m with immediate. \isz: 8 = one byte, 0 = of the operand size, 1 = one byte sign-extended ---- */
	.macro GRP1_IMM sz, isz
	.if \isz == 1
	ldrsb r2, [GPC], #1
	.if \sz == 16
	uxth r2, r2
	.endif
	.else
	IMM \sz, r2
	.endif
	.endm
	.macro GRP1_TAIL sz, isz	/* lr = address of the operand, the immediate not yet read */
	GRP1_IMM \sz, \isz
	ubfx r3, r0, #3, #3
	LDH \sz, r1, lr
	tbb [pc, r3]
70:	.byte (71f - 70b) / 2, (72f - 70b) / 2, (73f - 70b) / 2, (74f - 70b) / 2
	.byte (75f - 70b) / 2, (76f - 70b) / 2, (77f - 70b) / 2, (78f - 70b) / 2
71:	OP_ADD \sz
	b 79f
72:	OP_OR \sz
	b 79f
73:	OP_ADC \sz
	b 79f
74:	OP_SBB \sz
	b 79f
75:	OP_AND \sz
	b 79f
77:	OP_XOR \sz
	b 79f
78:	OP_CMP \sz
	b 80f
76:	OP_SUB \sz
79:	STH \sz, r1, lr
80:	NEXT
	.endm
	.macro GRP1 pfx, opc, sz, isz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	and r3, r0, #0x38
	cmp r3, #0x38
	bne 2f
	EARD \sz			/* CMP only reads */
	GRP1_IMM \sz, \isz
	OP_CMP \sz
	NEXT
2:	EAWP \sz
	mov lr, r1
	GRP1_TAIL \sz, \isz
1:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
	GRP1_TAIL \sz, \isz
	.endm
	GRP1 hb, 80, 8, 0
	.irp sz, 16, 32
	GRP1 h\sz, 81, \sz, 0
	GRP1 h\sz, 83, \sz, 1
	.endr

/* ---- INC DEC ---- */
	.macro INCDEC_R sz, dec, names:vararg
	.irp n, \names
	.thumb_func
h\sz\()_\n:
	.endr
	and r12, r0, #7
	LDREG \sz, r1, r12
	OP_INCDEC \sz, \dec
	STREG \sz, r1, r12
	NEXT
	.endm
	.irp sz, 16, 32
	INCDEC_R \sz, 0, 40, 41, 42, 43, 44, 45, 46, 47
	INCDEC_R \sz, 1, 48, 49, 4a, 4b, 4c, 4d, 4e, 4f
	.endr

/* ---- MOV ---- */
	.macro MOV_EG pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	REGIDX \sz, r3, r2
	LDREG \sz, r2, r3
	STH \sz, r2, r1
	NEXT
1:	REGIDX \sz, r3, r2
	LDREG \sz, r2, r3
	RMIDX \sz, r3, r1
	STREG \sz, r2, r3
	NEXT
	.endm
	.macro MOV_GE pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	REGIDX \sz, r3, r2
	STREG \sz, r1, r3
	NEXT
1:	RMIDX \sz, r3, r2
	LDREG \sz, r1, r3
	REGIDX \sz, r3, r2
	STREG \sz, r1, r3
	NEXT
	.endm
	.macro MOV_EI pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	IMM \sz, r2
	STH \sz, r2, r1
	NEXT
1:	IMM \sz, r2
	RMIDX \sz, r3, r1
	STREG \sz, r2, r3
	NEXT
	.endm
	MOV_EG hb, 88, 8
	MOV_GE hb, 8a, 8
	MOV_EI hb, c6, 8
	.irp sz, 16, 32
	MOV_EG h\sz, 89, \sz
	MOV_GE h\sz, 8b, \sz
	MOV_EI h\sz, c7, \sz
	.endr
	/* B0-B7: MOV r8, imm */
	H hb_b0
	.irp n, 1, 2, 3, 4, 5, 6, 7
	.thumb_func
hb_b\n:
	.endr
	and r3, r0, #3
	ubfx r2, r0, #2, #1
	ldrb r1, [GPC], #1
	orr r3, r2, r3, lsl #2
	strb r1, [CPU, r3]
	NEXT
	.macro MOV_RI sz
	H h\sz\()_b8
	.irp n, 9, a, b, c, d, e, f
	.thumb_func
h\sz\()_b\n:
	.endr
	and r3, r0, #7
	IMM \sz, r1
	STREG \sz, r1, r3
	NEXT
	.endm
	MOV_RI 16
	MOV_RI 32
	/* A0-A3: accumulator and a direct address (of the default address size: 67 goes to C) */
	.macro MOFFS
	ldr r3, [CPU, #C_asz]
	ldr r2, [CPU, #C_segD]
	cbz r3, 1f
	ldr r1, [GPC], #4
	b 2f
1:	ldrh r1, [GPC], #2
2:
	.endm
	.macro MOV_AO pfx, opc, sz
	H \pfx\()_\opc
	MOFFS
	RDMEM \sz
	STH \sz, r1, CPU
	NEXT
	.endm
	.macro MOV_OA pfx, opc, sz
	H \pfx\()_\opc
	MOFFS
	WPTR \sz
	LDH \sz, r2, CPU
	STH \sz, r2, r1
	NEXT
	.endm
	MOV_AO hb, a0, 8
	MOV_OA hb, a2, 8
	.irp sz, 16, 32
	MOV_AO h\sz, a1, \sz
	MOV_OA h\sz, a3, \sz
	.endr
	/* LEA */
	.irp sz, 16, 32
	H h\sz\()_8d
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs.w redo
	EA
	ubfx r3, r0, #3, #3
	STREG \sz, r1, r3
	NEXT
	.endr
	/* MOVZX MOVSX */
	.macro MOVX opc, sz, ssz, sign
	H h\sz\()_0f\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \ssz
	b 2f
1:	RMIDX \ssz, r3, r2
	LDREG \ssz, r1, r3
2:
	.if \sign
	SXT \ssz, r1, r1
	.endif
	ubfx r3, r0, #3, #3
	STREG \sz, r1, r3
	NEXT
	.endm
	.irp sz, 16, 32
	MOVX b6, \sz, 8, 0
	MOVX b7, \sz, 16, 0
	MOVX be, \sz, 8, 1
	MOVX bf, \sz, 16, 1
	.endr
	/* XCHG */
	.macro XCHG_EG pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	b 2f
1:	RMIDX \sz, r3, r2
	REGPTR \sz, r1, r3
2:	REGIDX \sz, r3, r2
	LDREG \sz, r2, r3
	LDH \sz, r12, r1
	STH \sz, r2, r1
	STREG \sz, r12, r3
	NEXT
	.endm
	XCHG_EG hb, 86, 8
	XCHG_EG h16, 87, 16
	XCHG_EG h32, 87, 32
	H hb_63				/* ARPL: in V86 mode #UD, the VMM's break point there (V86 callbacks) */
	ldr r1, [CPU, #C_fl]
	tst r1, #0x20000
	beq.w redo
	CSYNC
	mov r0, CPU
	bl vnb386_h_ud
	.macro XCHG_A sz
	H h\sz\()_91
	.irp n, 2, 3, 4, 5, 6, 7
	.thumb_func
h\sz\()_9\n:
	.endr
	and r3, r0, #7
	LDREG \sz, r1, r3
	LDH \sz, r2, CPU
	STH \sz, r1, CPU
	STREG \sz, r2, r3
	NEXT
	.endm
	XCHG_A 16
	XCHG_A 32
	H hb_90
	NEXT
	H h16_98
	ldrsb r1, [CPU, #R_AX]
	strh r1, [CPU, #R_AX]
	NEXT
	H h32_98
	ldrsh r1, [CPU, #R_AX]
	str r1, [CPU, #R_AX]
	NEXT
	H h16_99
	ldrsh r1, [CPU, #R_AX]
	asrs r1, r1, #15
	strh r1, [CPU, #R_DX]
	NEXT
	H h32_99
	ldr r1, [CPU, #R_AX]
	asrs r1, r1, #31
	str r1, [CPU, #R_DX]
	NEXT

/* ---- flags ---- */
	H hb_f8
	tst FAUX, #0x80000000
	it ne
	eorne FAUX, FAUX, #0xc0000000
	NEXT
	H hb_f9
	tst FAUX, #0x80000000
	it eq
	eoreq FAUX, FAUX, #0xc0000000
	NEXT
	H hb_f5
	eor FAUX, FAUX, #0xc0000000
	NEXT
	H hb_fc
	ldr r1, [CPU, #C_fl]
	bic r1, r1, #0x400
	str r1, [CPU, #C_fl]
	NEXT
	H hb_fd
	ldr r1, [CPU, #C_fl]
	orr r1, r1, #0x400
	str r1, [CPU, #C_fl]
	NEXT
	H hb_fa
	ldr r1, [CPU, #C_fl]
	ldr r3, [CPU, #C_cpl]
	ubfx r2, r1, #12, #2
	cmp r2, r3
	blo.w redo
	bic r1, r1, #0x200
	str r1, [CPU, #C_fl]
	NEXT

/* ---- jumps and calls ---- */
	.macro JCC8 opc, cc
	H hb_\opc
	ldrsb r0, [GPC], #1
	JCOND \cc, 1f
	NEXT
1:	JREL
	.endm
	JCC8 70, 0
	JCC8 71, 1
	JCC8 72, 2
	JCC8 73, 3
	JCC8 74, 4
	JCC8 75, 5
	JCC8 76, 6
	JCC8 77, 7
	JCC8 78, 8
	JCC8 79, 9
	JCC8 7c, 12
	JCC8 7d, 13
	JCC8 7e, 14
	JCC8 7f, 15
	H hb_eb
	ldrsb r0, [GPC], #1
	JREL
	.macro JCCV sz, opc, cc
	H h\sz\()_0f\opc
	IMMS \sz, r0
	JCOND \cc, 1f
	NEXT
1:	JREL
	.endm
	.irp sz, 16, 32
	JCCV \sz, 80, 0
	JCCV \sz, 81, 1
	JCCV \sz, 82, 2
	JCCV \sz, 83, 3
	JCCV \sz, 84, 4
	JCCV \sz, 85, 5
	JCCV \sz, 86, 6
	JCCV \sz, 87, 7
	JCCV \sz, 88, 8
	JCCV \sz, 89, 9
	JCCV \sz, 8c, 12
	JCCV \sz, 8d, 13
	JCCV \sz, 8e, 14
	JCCV \sz, 8f, 15
	H h\sz\()_e9
	IMMS \sz, r0
	JREL
	H h\sz\()_e8
	ldr r1, [CPU, #C_pcbase]
	add r0, GPC, #(\sz / 8)
	subs r0, r0, r1
	SPUSH \sz
	IMMS \sz, r0
	JREL
	H h\sz\()_c3
	POPX \sz
	mov r0, r1
	JABS
	H h\sz\()_c2
	ldrh r0, [GPC]
	POPX \sz, R_SP, 1
	mov r0, r1
	JABS
	.endr
	/* LOOP, JCXZ with the default address size */
	H hb_e2
	ldr r3, [CPU, #C_asz]
	ldrsb r0, [GPC], #1
	cbz r3, 1f
	ldr r1, [CPU, #R_CX]
	subs r1, r1, #1
	str r1, [CPU, #R_CX]
	b 2f
1:	ldrh r1, [CPU, #R_CX]
	subs r1, r1, #1
	strh r1, [CPU, #R_CX]
	uxth r1, r1
2:	cbnz r1, 3f
	NEXT
3:	JREL
	H hb_e3
	ldr r3, [CPU, #C_asz]
	ldrsb r0, [GPC], #1
	ldr r1, [CPU, #R_CX]
	cbnz r3, 1f
	uxth r1, r1
1:	cbz r1, 3f
	NEXT
3:	JREL

/* ---- stack ---- */
	.macro STACK sz
	H h\sz\()_50
	.irp n, 1, 2, 3, 4, 5, 6, 7
	.thumb_func
h\sz\()_5\n:
	.endr
	and r1, r0, #7
	LDREG \sz, r0, r1
	SPUSH \sz
	NEXT
	H h\sz\()_58
	.irp n, 9, a, b, c, d, e, f
	.thumb_func
h\sz\()_5\n:
	.endr
	POPX \sz
	and r3, r0, #7
	STREG \sz, r1, r3
	NEXT
	H h\sz\()_68
	IMM \sz, r0
	SPUSH \sz
	NEXT
	H h\sz\()_6a
	ldrsb r0, [GPC], #1
	SPUSH \sz
	NEXT
	H h\sz\()_c9			/* LEAVE */
	POPX \sz, R_BP
	STH \sz, r1, CPU, R_BP
	NEXT
	.endm
	.purgem STH
	.macro STH sz, rv, rp, off=0
	.if \sz == 8
	strb \rv, [\rp, #\off]
	.elseif \sz == 16
	strh \rv, [\rp, #\off]
	.else
	str \rv, [\rp, #\off]
	.endif
	.endm
	STACK 16
	STACK 32
	/* PUSH of a segment register: SP moves by the operand size, two bytes are written */
	.macro PUSHS sz, opc, seg
	H h\sz\()_\opc
	ldr r0, [CPU, #(\seg + S_SEL)]
	SPUSH \sz, 16
	NEXT
	.endm
	.irp sz, 16, 32
	PUSHS \sz, 06, C_SEG_ES
	PUSHS \sz, 0e, C_SEG_CS
	PUSHS \sz, 16, C_SEG_SS
	PUSHS \sz, 1e, C_SEG_DS
	PUSHS \sz, 0fa0, C_SEG_FS
	PUSHS \sz, 0fa8, C_SEG_GS
	.endr

/* ---- F6 F7: TEST NOT NEG (MUL and DIV go to C) ---- */
	.macro GRP3 pfx, opc, sz
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	ubfx r3, r0, #3, #3
	cmp r3, #4
	bhs 7f
	cmp r3, #2
	bhs 3f
	cmp r0, #0xc0			/* TEST r/m, imm */
	bhs 1f
	EARD \sz
	b 2f
1:	RMIDX \sz, r3, r2
	LDREG \sz, r1, r3
2:	IMM \sz, r2
	OP_TEST \sz
	NEXT
3:	cmp r0, #0xc0
	bhs 4f
	EAWP \sz
	mov lr, r1
	b 5f
4:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
5:	LDH \sz, r2, lr
	tst r0, #8
	bne 6f
	mvns r1, r2			/* NOT: no flags */
	STH \sz, r1, lr
	NEXT
6:	movs r1, #0			/* NEG = 0 - operand */
	OP_SUB \sz
	STH \sz, r1, lr
	NEXT
7:	cmp r0, #0xc0			/* MUL IMUL DIV IDIV: C */
	bhs 8f
	EARD \sz
	b 9f
8:	RMIDX \sz, r3, r2
	LDREG \sz, r1, r3
9:	/* r1 = operand. MUL, IMUL, DIV as muldiv*() in vnb386.c does them; what has to be looked at closer there */
	and r3, r0, #0x38
	cmp r3, #0x28
	beq 12f
	bhi 13f
	.if \sz == 8			/* MUL */
	ldrb r2, [CPU, #R_AX]
	mul r1, r1, r2
	strh r1, [CPU, #R_AX]
	sxth FRES, r1
	lsrs r2, r1, #8
	.elseif \sz == 16
	ldrh r2, [CPU, #R_AX]
	mul r1, r1, r2
	lsrs r2, r1, #16
	strh r1, [CPU, #R_AX]
	strh r2, [CPU, #R_DX]
	mov FRES, r1
	.else
	ldr r2, [CPU, #R_AX]
	umull r1, r2, r1, r2
	str r1, [CPU, #R_AX]
	str r2, [CPU, #R_DX]
	mov FRES, r1
	cmp r2, #0
	.endif
	ite ne				/* CF = OF = the upper half counts */
	movne FAUX, #0x80000000
	moveq FAUX, #0
	NEXT
12:	.if \sz == 8			/* IMUL */
	ldrsb r2, [CPU, #R_AX]
	sxtb r1, r1
	mul r1, r1, r2
	strh r1, [CPU, #R_AX]
	mov FRES, r1
	sxtb r2, r1
	cmp r2, r1
	.elseif \sz == 16
	ldrsh r2, [CPU, #R_AX]
	sxth r1, r1
	mul r1, r1, r2
	lsrs r2, r1, #16
	strh r1, [CPU, #R_AX]
	strh r2, [CPU, #R_DX]
	mov FRES, r1
	sxth r2, r1
	cmp r2, r1
	.else
	ldr r2, [CPU, #R_AX]
	smull r1, r2, r1, r2
	str r1, [CPU, #R_AX]
	str r2, [CPU, #R_DX]
	mov FRES, r1
	cmp r2, r1, asr #31
	.endif
	ite ne
	movne FAUX, #0x80000000
	moveq FAUX, #0
	NEXT
13:	tst r0, #8			/* DIV; IDIV in C */
	bne 14f
	cmp r1, #0
	beq 14f
	.if \sz == 8
	ldrh r2, [CPU, #R_AX]
	cmp r2, #5
	beq 14f
	udiv r3, r2, r1
	cmp r3, #0xff
	bhi 14f
	mls r2, r3, r1, r2
	orr r3, r3, r2, lsl #8
	strh r3, [CPU, #R_AX]
	.elseif \sz == 16
	ldrh r2, [CPU, #R_AX]
	ldrh r3, [CPU, #R_DX]
	orr r2, r2, r3, lsl #16
	movw r3, #0x5555
	cmp r2, r3
	beq 14f
	udiv r3, r2, r1
	lsrs r12, r3, #16
	bne 14f
	mls r2, r3, r1, r2
	strh r3, [CPU, #R_AX]
	strh r2, [CPU, #R_DX]
	.else
	ldr r3, [CPU, #R_DX]
	ldr r2, [CPU, #R_AX]
	cmp r3, #0
	bne 14f
	udiv r3, r2, r1
	mls r2, r3, r1, r2
	str r3, [CPU, #R_AX]
	str r2, [CPU, #R_DX]
	.endif
	NEXT
14:	mov r2, r1
	ubfx r1, r0, #3, #3
	movs r3, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_muldiv
	b.w c_done
	.endm
	GRP3 hb, f6, 8
	GRP3 h16, f7, 16
	GRP3 h32, f7, 32

/* ---- FE FF: INC DEC, and for FF near CALL, JMP, PUSH of r/m (far forms go to C) ---- */
	.macro GRP5_INCDEC sz
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	mov lr, r1
	LDH \sz, r1, r1
	tst r0, #8
	bne 3f
2:	OP_INCDEC \sz, 0
	STH \sz, r1, lr
	NEXT
1:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
	LDH \sz, r1, lr
	tst r0, #8
	beq 2b
3:	OP_INCDEC \sz, 1
	STH \sz, r1, lr
	NEXT
	.endm
	H hb_fe
	ldrb r0, [GPC], #1
	tst r0, #0x30
	bne.w redo
	GRP5_INCDEC 8
	.macro GRP5 sz
	H h\sz\()_ff
	ldrb r0, [GPC], #1
	ubfx r3, r0, #3, #3
	tbh [pc, r3, lsl #1]
70:	.short (71f - 70b) / 2, (71f - 70b) / 2, (72f - 70b) / 2, (73f - 70b) / 2
	.short (74f - 70b) / 2, (73f - 70b) / 2, (76f - 70b) / 2, (79f - 70b) / 2
79:	b.w redo
73:	cmp r0, #0xc0			/* far CALL, JMP through memory */
	bhs 79b
	EA
	mov r12, r1
	movs r3, #(\sz / 8)
	mov r1, r2
	tst r0, #0x10
	it ne
	orrne r3, r3, #16
	mov r2, r12
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_farmem
	b.w far_done
71:	GRP5_INCDEC \sz
	/* the r/m operand into r1 */
	.macro GRP5_GETE
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	b 2f
1:	and r3, r0, #7
	LDREG \sz, r1, r3
2:
	.endm
72:	GRP5_GETE			/* CALL */
	str r1, [CPU, #C_asm_v]
	ldr r1, [CPU, #C_pcbase]
	subs r0, GPC, r1
	SPUSH \sz
	ldr r0, [CPU, #C_asm_v]
	JABS
74:	GRP5_GETE			/* JMP */
	mov r0, r1
	JABS
76:	GRP5_GETE			/* PUSH */
	mov r0, r1
	SPUSH \sz
	NEXT
	.purgem GRP5_GETE
	.endm
	GRP5 16
	GRP5 32

/* ---- shifts and rotates C0 C1 D0 D1 D2 D3. \cnt: 0 = immediate, 1 = one, 2 = CL. RCL and RCR by one only. ---- */
	.macro CUT sz, r
	.if \sz == 8
	uxtb \r, \r
	.elseif \sz == 16
	uxth \r, \r
	.endif
	.endm
	.macro SHIFTS pfx, opc, sz, cnt
	H \pfx\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP \sz
	mov lr, r1
	b 2f
1:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
2:
	.if \cnt == 0
	ldrb r2, [GPC], #1
	ands r2, r2, #31
	beq.w 99f
	.elseif \cnt == 1
	movs r2, #1
	.else
	ldrb r2, [CPU, #R_CX]
	ands r2, r2, #31
	beq.w 99f
	.endif
	LDH \sz, r1, lr
	ubfx r3, r0, #3, #3
	tbh [pc, r3, lsl #1]
70:	.short (71f - 70b) / 2, (72f - 70b) / 2, (73f - 70b) / 2, (74f - 70b) / 2
	.short (75f - 70b) / 2, (76f - 70b) / 2, (75f - 70b) / 2, (78f - 70b) / 2
71:	/* ROL: CF = the new bit 0, OF = CF ^ the new top bit; the other flags stay */
	.if \sz == 32
	rsb r3, r2, #32
	ror r1, r1, r3
	.else
	and r2, r2, #(\sz - 1)
	orr r1, r1, r1, lsl #\sz
	rsb r3, r2, #\sz
	lsr r1, r1, r3
	CUT \sz, r1
	.endif
	bic FAUX, FAUX, #0xc0000000
	lsr r3, r1, #(\sz - 1)
	orr FAUX, FAUX, r1, lsl #31
	orr FAUX, FAUX, r3, lsl #30
	b 98f
72:	/* ROR: CF = the new top bit, OF = the two top bits differ */
	.if \sz == 32
	ror r1, r1, r2
	and r3, r1, #0xc0000000
	.else
	and r2, r2, #(\sz - 1)
	orr r1, r1, r1, lsl #\sz
	lsr r1, r1, r2
	CUT \sz, r1
	lsl r3, r1, #(32 - \sz)
	and r3, r3, #0xc0000000
	.endif
	bic FAUX, FAUX, #0xc0000000
	orr FAUX, FAUX, r3
	b 98f
73:	/* RCL by one */
	.if \cnt != 1
	b.w redo
	.elseif \sz == 32
	lsls r3, r1, #1
	orr r1, r3, FAUX, lsr #31
	bic FAUX, FAUX, #0xc0000000
	it cs
	orrcs FAUX, FAUX, #0x80000000
	lsr r3, r1, #31
	orr FAUX, FAUX, r3, lsl #30
	b 98f
	.else
	lsl r3, r1, #1
	orr r1, r3, FAUX, lsr #31
	bic FAUX, FAUX, #0xc0000000
	lsl r3, r1, #(31 - \sz)
	and r3, r3, #0xc0000000
	orr FAUX, FAUX, r3
	b 98f
	.endif
74:	/* RCR by one */
	.if \cnt != 1
	b.w redo
	.else
	lsrs r3, r1, #1
	lsr r1, FAUX, #31
	orr r1, r3, r1, lsl #(\sz - 1)
	eor r3, r1, r1, lsl #1
	lsr r3, r3, #(\sz - 1)
	and r3, r3, #1
	bic FAUX, FAUX, #0xc0000000
	it cs
	orrcs FAUX, FAUX, #0xc0000000
	eor FAUX, FAUX, r3, lsl #30
	b 98f
	.endif
75:	/* SHL: CF = the last bit out, OF = CF ^ the new top bit */
	.if \sz == 32
	lsls r1, r1, r2
	and FAUX, r1, #0x80000000
	lsr FAUX, FAUX, #1
	it cs
	orrcs FAUX, FAUX, #0x80000000
	mov FRES, r1
	.else
	lsl r1, r1, r2
	lsl FAUX, r1, #(31 - \sz)
	and FAUX, FAUX, #0xc0000000
	SXT \sz, FRES, r1
	.endif
	b 98f
76:	/* SHR: CF = the last bit out, OF = the old top bit */
	lsr FAUX, r1, #(\sz - 1)
	lsl FAUX, FAUX, #30
	lsrs r1, r1, r2
	it cs
	eorcs FAUX, FAUX, #0xc0000000
	SXT \sz, FRES, r1
	b 98f
78:	/* SAR: OF = 0 */
	SXT \sz, r1, r1
	asrs r1, r1, r2
	ite cs
	movcs FAUX, #0xc0000000
	movcc FAUX, #0
	mov FRES, r1
98:	STH \sz, r1, lr
99:	NEXT
	.endm
	SHIFTS hb, c0, 8, 0
	SHIFTS hb, d0, 8, 1
	SHIFTS hb, d2, 8, 2
	.irp sz, 16, 32
	SHIFTS h\sz, c1, \sz, 0
	SHIFTS h\sz, d1, \sz, 1
	SHIFTS h\sz, d3, \sz, 2
	.endr

/* ---- SETcc ---- */
	.macro SETCC opc, cc
	H hb_0f\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EAWP 8
	mov lr, r1
	b 2f
1:	RMIDX 8, r3, r2
	add lr, CPU, r3
2:	mov r12, #1
	JCOND \cc, 3f
	mov r12, #0
3:	strb r12, [lr]
	NEXT
	.endm
	SETCC 90, 0
	SETCC 91, 1
	SETCC 92, 2
	SETCC 93, 3
	SETCC 94, 4
	SETCC 95, 5
	SETCC 96, 6
	SETCC 97, 7
	SETCC 98, 8
	SETCC 99, 9
	SETCC 9c, 12
	SETCC 9d, 13
	SETCC 9e, 14
	SETCC 9f, 15

/* ================================================================== decoded here, carried out by C (vnb386_h_*) */
	.if S_SIZE != 40
	.error "the segment register arithmetic below wants sizeof(Seg) == 40"
	.endif
	.if DC_SIZE != 8
	.error "SEGFAST indexes cpu->dc[] in steps of 8"
	.endif
/* seg_load()'s short way: a data segment register (cpu->segok), the selector's descriptor place remembered (cpu->dc),
 * the descriptor present and not a system one. r1 = segment register, r2 = selector (16 bits). Done: falls through.
 * Else to \slow with r1, r2 as they were. Changes r3, r12, lr. */
	.macro SEGFAST slow
	ldr r3, [CPU, #C_segok]
	lsr r3, r3, r1
	lsls r3, r3, #31
	beq.w 61f
	eor r12, r2, r2, lsr #5
	ubfx r12, r12, #3, #DC_BITS
	add r12, CPU, r12, lsl #3
	ldr r3, [r12, #C_dc]
	cmp r3, r2
	bne \slow
	ldr lr, [r12, #(C_dc + 4)]	/* the 8 descriptor bytes, wherever they are */
	ldr r12, [lr, #4]
	and r3, r12, #0x9000
	cmp r3, #0x9000
	bne \slow
	ldr r3, [lr]
	and lr, r12, #0xff
	lsr r3, r3, #16
	orr r3, r3, lr, lsl #16
	and lr, r12, #0xff000000
	orr r3, r3, lr			/* base */
	add r1, r1, r1, lsl #2
	add r1, CPU, r1, lsl #3
	ubfx r12, r12, #8, #16
	mov lr, #-1
	str r3, [r1, #(C_SEG_ES + S_BASE)]
	str lr, [r1, #(C_SEG_ES + S_RTOP)]
	str lr, [r1, #(C_SEG_ES + S_WTOP)]
	str r12, [r1, #(C_SEG_ES + S_ATTR)]
	str r2, [r1, #(C_SEG_ES + S_SEL)]
62:	.subsection 1
61:	bl seg_real
	beq.w 62b
	b.w \slow
	.previous
	.endm
/* seg_put_real(): ES DS FS GS in real or V86 mode. eq: done; ne: not that case, r1 and r2 as they were */
	H seg_real
	ldr r3, [CPU, #C_fl]
	mov r12, #0x39
	lsr r12, r12, r1
	lsls r12, r12, #31
	beq 2f
	tst r3, #0x20000
	bne 1f
	ldr r3, [CPU, #C_cr0]
	lsls r3, r3, #31
	it ne
	bxne lr
	add r3, r1, r1, lsl #2		/* real mode: hb too, as seg_hb() */
	add r3, CPU, r3, lsl #3
	ldr r12, [CPU, #C_low_max]
	cmp r12, r2, lsl #4
	ldr r12, [CPU, #C_mem]
	ite hi
	addhi r12, r12, r2, lsl #4
	movls r12, #0
	str r12, [r3, #(C_SEG_ES + S_HB)]
1:	add r1, r1, r1, lsl #2
	add r1, CPU, r1, lsl #3
	mov r3, #-1
	lsl r12, r2, #4
	str r3, [r1, #(C_SEG_ES + S_RTOP)]
	str r3, [r1, #(C_SEG_ES + S_WTOP)]
	str r12, [r1, #(C_SEG_ES + S_BASE)]
	movw r3, #0xffff
	str r2, [r1, #(C_SEG_ES + S_SEL)]
	str r3, [r1, #(C_SEG_ES + S_LIMIT)]
	movs r3, #0
	str r3, [r1, #(C_SEG_ES + S_ATTR)]
	bx lr
2:	cmp r3, #-1			/* ne: fl is never that */
	bx lr
	H hb_8e				/* MOV segment register, r/m16 */
	ldrb r0, [GPC], #1
	ubfx r3, r0, #3, #3
	cmp r3, #1
	beq.w redo
	cmp r3, #5
	bhi.w redo
	cmp r0, #0xc0
	bhs 1f
	EARD 16
	b 2f
1:	and r3, r0, #7
	ldrh r1, [CPU, r3, lsl #2]
2:	mov r2, r1
	ubfx r1, r0, #3, #3
	SEGFAST 5f
	NEXT
5:	CSYNC
	mov r0, CPU
	bl vnb386_h_sreg
	ldr CNT, [CPU, #C_left]
	NEXT
	.macro MOV_ES sz		/* MOV r/m, segment register */
	H h\sz\()_8c
	ldrb r0, [GPC], #1
	ubfx r3, r0, #3, #3
	cmp r3, #5
	bhi.w redo
	cmp r0, #0xc0
	bhs 1f
	EAWP 16
	ubfx r3, r0, #3, #3
	add r3, r3, r3, lsl #2
	add r3, CPU, r3, lsl #3
	ldr r2, [r3, #(C_SEG_ES + S_SEL)]
	strh r2, [r1]
	NEXT
1:	add r3, r3, r3, lsl #2
	add r3, CPU, r3, lsl #3
	ldr r2, [r3, #(C_SEG_ES + S_SEL)]
	and r3, r0, #7
	STREG \sz, r2, r3
	NEXT
	.endm
	MOV_ES 16
	MOV_ES 32
	.macro POPS sz, opc, i
	H h\sz\()_\opc
	ldr r3, [CPU, #C_spm]		/* the selector from the stack page of the last push, else all of it in C */
	ldr r1, [CPU, #R_SP]
	and r1, r1, r3
	ldrd r2, r12, [CPU, #C_stk_off]
	add r0, r1, #(\sz / 8)
	sub r2, r1, r2
	cmp r2, r12
	bhs 5f
	ldr r12, [CPU, #C_stk_host]
	ldrh r2, [r12, r1]
	movs r1, #\i
	SEGFAST 5f
	ldr r3, [CPU, #C_spm]
	adds r3, r3, #1
	ite eq
	streq r0, [CPU, #R_SP]
	strhne r0, [CPU, #R_SP]
	NEXT
5:	movs r1, #\i
	movs r2, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_popseg
	ldr CNT, [CPU, #C_left]
	NEXT
	.endm
	/* PUSHA, POPA with 32 bits when all eight lie in the page of the last push */
	.macro STK8 at		/* r1 = where it starts -> r2 = host address, r3 = spm */
	ldrd r2, r12, [CPU, #C_stk_off]
	sub r2, r1, r2
	cmp r2, r12
	bhs 5f
	add lr, r2, #28
	cmp lr, r12
	bhs 5f
	add lr, r1, #31			/* a 16-bit SP must not wrap in between */
	cmp lr, r3
	bhi 5f
	ldr r12, [CPU, #C_stk_host]
	add r2, r1, r12
	.endm
	.macro CPYREG frm, fo, to, too
	ldr r12, [\frm, #\fo]
	str r12, [\to, #\too]
	.endm
	H h32_60
	ldr r3, [CPU, #C_spm]
	ldr r1, [CPU, #R_SP]
	subs r1, r1, #32
	and r1, r1, r3
	STK8
	CPYREG CPU, R_DI, r2, 0
	CPYREG CPU, R_SI, r2, 4
	CPYREG CPU, R_BP, r2, 8
	CPYREG CPU, R_SP, r2, 12
	CPYREG CPU, R_BX, r2, 16
	CPYREG CPU, R_DX, r2, 20
	CPYREG CPU, R_CX, r2, 24
	CPYREG CPU, R_AX, r2, 28
1:	adds r3, r3, #1
	ite eq
	streq r1, [CPU, #R_SP]
	strhne r1, [CPU, #R_SP]
	NEXT
5:	movs r1, #4
	CSYNC
	mov r0, CPU
	bl vnb386_h_pusha
	NEXT
	H h32_61
	ldr r3, [CPU, #C_spm]
	ldr r1, [CPU, #R_SP]
	and r1, r1, r3
	STK8
	CPYREG r2, 0, CPU, R_DI
	CPYREG r2, 4, CPU, R_SI
	CPYREG r2, 8, CPU, R_BP
	CPYREG r2, 16, CPU, R_BX
	CPYREG r2, 20, CPU, R_DX
	CPYREG r2, 24, CPU, R_CX
	CPYREG r2, 28, CPU, R_AX
	adds r1, r1, #32
	b 1b
5:	movs r1, #4
	CSYNC
	mov r0, CPU
	bl vnb386_h_popa
	NEXT
	.macro PUSHF sz
	H h\sz\()_9c
	ldr r1, [CPU, #C_fl]
	tst r1, #0x20000
	beq 1f
	.if \sz == 32
	b 5f
	.else
	ubfx r2, r1, #12, #2		/* V86: only with IOPL 3 */
	cmp r2, #3
	blo 5f
	.endif
1:	GETARITH r0, r2, r3
	orr r0, r0, r1
	.if \sz == 32
	bic r0, r0, #0x10000
	.endif
	SPUSH \sz
	NEXT
5:	movs r1, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_pushf
	NEXT
	.endm
	.macro POPF sz
	H h\sz\()_9d
	ldr r0, [CPU, #C_fl]
	ldr r2, [CPU, #C_cpl]
	.if \sz == 32
	mov lr, #0x20000		/* what stays: VM; at CPL > 0 IOPL; at CPL > IOPL IF */
	.else
	mov lr, #-1
	lsl lr, lr, #16
	.endif
	ubfx r1, r0, #12, #2
	cbz r2, 2f
	orr lr, lr, #0x3000
	cmp r1, r2
	it lo
	orrlo lr, lr, #0x200
	tst r0, #0x20000
	beq 2f
	cmp r1, #3
	blo 5f
2:	ldr r3, [CPU, #C_spm]
	ldr r1, [CPU, #R_SP]
	and r1, r1, r3
	ldrd r2, r12, [CPU, #C_stk_off]
	sub r2, r1, r2
	cmp r2, r12
	bhs 5f
	ldr r12, [CPU, #C_stk_host]
	.if \sz == 32
	ldr r1, [r12, r1]
	.else
	ldrh r1, [r12, r1]
	.endif
	and r0, r0, lr
	bic r2, r1, lr
	ldr r3, [CPU, #C_flmask]
	orr r2, r2, r0
	and r2, r2, r3
	bic r2, r2, #0x8d0		/* the arithmetic flags live elsewhere */
	bic r2, r2, #5
	orr r2, r2, #2
	tst r2, #0x100			/* single step, or an interrupt can come in now: C */
	bne 5f
	tst r2, #0x200
	beq 3f
	ldrb r3, [CPU, #C_intr]
	cbnz r3, 5f
3:	str r2, [CPU, #C_fl]
	ldr r3, [CPU, #C_spm]
	ldr r0, [CPU, #R_SP]
	add r0, r0, #(\sz / 8)
	adds r3, r3, #1
	ite eq
	streq r0, [CPU, #R_SP]
	strhne r0, [CPU, #R_SP]
	SETARITH r1, r2, r3
	NEXT
5:	movs r1, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_popf
	b.w c_done
	.endm
	/* POP to memory: the stack is read, then the address formed with SP already moved: one that uses ESP goes to C */
	.macro POPE sz
	H h\sz\()_8f
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs.w redo
	ldr r3, [CPU, #C_asz]
	cbz r3, 1f
	and r1, r0, #7
	cmp r1, #4
	bne 1f
	ldrb r1, [GPC]
	and r1, r1, #7
	cmp r1, #4
	beq.w redo
1:	ldr r3, [CPU, #C_spm]
	ldr r1, [CPU, #R_SP]
	ldrd r2, r12, [CPU, #C_stk_off]
	and r1, r1, r3
	sub r2, r1, r2
	cmp r2, r12
	bhs.w 7f
	ldr r12, [CPU, #C_stk_host]
	.if \sz == 16
	ldrh r1, [r12, r1]
	.else
	ldr r1, [r12, r1]
	.endif
6:	ldr r12, [CPU, #C_ea_tabw]	/* EAWP, with the value in r0 meanwhile */
	ldr r12, [r12, r0, lsl #2]
	mov r0, r1
	blx r12
	ldr r3, [CPU, #C_spm]
	ldr r2, [CPU, #R_SP]
	STH \sz, r0, r1
	adds r3, r3, #1
	add r2, r2, #(\sz / 8)
	ite eq
	streq r2, [CPU, #R_SP]
	strhne r2, [CPU, #R_SP]
	NEXT
	.subsection 1
7:	add r2, CPU, #C_SEG_SS
	RDMEM \sz
	b.w 6b
	.previous
	.endm
	.macro CCALL1 name, fn, a1	/* fn(cpu, a1), which changes nothing that lives in our registers */
	H \name
	movs r1, #\a1
	CSYNC
	mov r0, CPU
	bl \fn
	NEXT
	.endm
	.irp sz, 16, 32
	POPS \sz, 07, 0
	POPS \sz, 17, 2
	POPS \sz, 1f, 3
	POPS \sz, 0fa1, 4
	POPS \sz, 0fa9, 5
	PUSHF \sz
	POPF \sz
	POPE \sz
	H h\sz\()_c8
	ldrh r2, [GPC], #2
	ldrb r3, [GPC], #1
	movs r1, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_enter
	NEXT
	.endr
	CCALL1 h16_60, vnb386_h_pusha, 2
	CCALL1 h16_61, vnb386_h_popa, 2
	H hb_fb
	ldr r1, [CPU, #C_fl]
	ldr r3, [CPU, #C_cpl]
	ubfx r2, r1, #12, #2
	cmp r2, r3
	blo 5f
	ldrb r2, [CPU, #C_intr]
	cbnz r2, 5f
	cmp CNT, #1			/* the next instruction must still belong to this slice */
	blt 5f
	orr r1, r1, #0x200
	str r1, [CPU, #C_fl]
	NEXT
5:	CSYNC
	mov r0, CPU
	bl vnb386_h_sti
	ldr CNT, [CPU, #C_left]
	NEXT
	/* r1 = SI or DI as an address of the address size, r2 = its segment */
	.macro STRIDX r, seg=0
	ldr r3, [CPU, #C_asz]
	ldr r1, [CPU, #\r]
	.if \seg
	ldr r2, [CPU, #\seg]
	.else
	add r2, CPU, #C_SEG_ES
	.endif
	cbnz r3, 60f
	uxth r1, r1
60:
	.endm
	.macro IDXSTEP n, r		/* SI or DI moves on by one element. Changes r1-r3 */
	ldr r2, [CPU, #C_fl]
	ldr r3, [CPU, #C_asz]
	ldr r1, [CPU, #\r]
	tst r2, #0x400
	ite eq
	addeq r1, r1, #\n
	subne r1, r1, #\n
	cmp r3, #0
	ite ne
	strne r1, [CPU, #\r]
	strheq r1, [CPU, #\r]
	.endm
	/* LODS and STOS without REP */
	.macro LODS1 name, opc, n
	H \name
	ldr r1, [CPU, #C_rep]
	cbnz r1, 90f
	STRIDX R_SI, C_segD
	RDMEM (\n * 8)
	STH (\n * 8), r1, CPU
	IDXSTEP \n, R_SI
	NEXT
90:	movs r1, #0x\opc
	movs r2, #\n
	b.w string_c
	.endm
	.macro STOS1 name, opc, n
	H \name
	ldr r1, [CPU, #C_rep]
	cbnz r1, 90f
	STRIDX R_DI
	WPTR (\n * 8)
	ldr r2, [CPU, #R_AX]
	STH (\n * 8), r2, r1
	IDXSTEP \n, R_DI
	NEXT
90:	movs r1, #0x\opc
	movs r2, #\n
	b.w string_c
	.endm
	/* string instructions, with or without REP */
	.macro STRING name, opc, nb
	H \name
	movs r1, #0x\opc
	movs r2, #\nb
	b.w string_c
	.endm
/* REP MOVS, going up or down (the VMM moves the client registers down, STD), short (longer ones are better off in C, which copies words and can use the platform's bursts), source and
 * destination each inside one page that the TLB has: copied here by elements, as the instruction does. Anything else: C. */
	.macro MOVS_FAST n, sh, lim
	ldr r1, [CPU, #C_rep]
	ldr r2, [CPU, #C_fl]
	ldr r3, [CPU, #C_asz]
	cmp r1, #0
	beq 80f
	ldr r0, [CPU, #R_CX]
	ldr r1, [CPU, #R_SI]
	ldr r2, [CPU, #R_DI]
	cbnz r3, 1f
	uxth r0, r0
	uxth r1, r1
	uxth r2, r2
1:	cmp r0, #\lim
	bhi 90f
	cmp r0, #0
	beq.w 99f
	.if \sh
	lsls r0, r0, #\sh		/* bytes */
	.endif
	ldr r12, [CPU, #C_fl]
	tst r12, #0x400
	beq 6f
	sub r12, r0, #\n		/* down: r1, r2 = the lowest addresses */
	cbnz r3, 5f
	cmp r1, r12
	blo 90f
	cmp r2, r12
	blo 90f
5:	sub r1, r1, r12
	sub r2, r2, r12
6:	cbnz r3, 2f
	add r3, r1, r0			/* 16-bit addresses: not up to where they wrap */
	cmp r3, #0x10000
	bhi 90f
	add r3, r2, r0
	cmp r3, #0x10000
	bhi 90f
2:	ldr r12, [CPU, #C_segD]		/* source */
	ldrd r3, lr, [r12, #S_BASE]
	cmp r1, lr
	bhs 90f
	add r3, r3, r1
	ldr r12, [CPU, #C_tlb]
	ubfx lr, r3, #0, #12
	add lr, lr, r0
	cmp lr, #4096
	bhi 90f
	ubfx lr, r3, #12, #TLB_BITS
	add r12, r12, lr, lsl #T_SHIFT
	ldr lr, [r12, #T_RTAG]
	cmp lr, r3, lsr #12
	bne 90f
	ldr r12, [r12, #T_ADD]
	ldr lr, [CPU, #(C_SEG_ES + S_WTOP)]
	add r1, r12, r3			/* host address of the source */
	ldr r3, [CPU, #(C_SEG_ES + S_BASE)]
	cmp r2, lr			/* destination */
	bhs 90f
	add r3, r3, r2
	ldr r12, [CPU, #C_tlb]
	ubfx lr, r3, #0, #12
	add lr, lr, r0
	cmp lr, #4096
	bhi 90f
	ubfx lr, r3, #12, #TLB_BITS
	add r12, r12, lr, lsl #T_SHIFT
	ldrd lr, r12, [r12, #T_WTAG]
	cmp lr, r3, lsr #12
	bne 90f
	add r2, r12, r3
	ldr r12, [CPU, #C_fl]
	add r3, r1, r0
	tst r12, #0x400
	bne 7f
3:
	.if \n == 1
	ldrb r12, [r1], #1
	strb r12, [r2], #1
	.elseif \n == 2
	ldrh r12, [r1], #2
	strh r12, [r2], #2
	.else
	ldr r12, [r1], #4
	str r12, [r2], #4
	.endif
	cmp r1, r3
	blo 3b
8:	ldr r3, [CPU, #C_asz]
	ldr r1, [CPU, #R_SI]
	ldr r2, [CPU, #R_DI]
	movs r12, #0
	add r1, r1, r0
	add r2, r2, r0
	cbz r3, 4f
	str r1, [CPU, #R_SI]
	str r2, [CPU, #R_DI]
	str r12, [CPU, #R_CX]
	b 99f
4:	strh r1, [CPU, #R_SI]
	strh r2, [CPU, #R_DI]
	strh r12, [CPU, #R_CX]
	b 99f
7:	add r2, r2, r0
71:	.if \n == 1
	ldrb r12, [r3, #-1]!
	strb r12, [r2, #-1]!
	.elseif \n == 2
	ldrh r12, [r3, #-2]!
	strh r12, [r2, #-2]!
	.else
	ldr r12, [r3, #-4]!
	str r12, [r2, #-4]!
	.endif
	cmp r3, r1
	bhi 71b
	rsb r0, r0, #0
	b 8b
80:	/* no REP */
	STRIDX R_SI, C_segD
	RDMEM (\n * 8)
	mov lr, r1
	STRIDX R_DI
	WPTR (\n * 8)
	STH (\n * 8), lr, r1
	IDXSTEP \n, R_SI
	IDXSTEP \n, R_DI
99:
	.endm
	.macro STRING_MOVS name, opc, n, sh, lim
	H \name
	MOVS_FAST \n, \sh, \lim
	NEXT
90:	movs r1, #0x\opc
	movs r2, #\n
	b.w string_c
	.endm
	STRING_MOVS hb_a4, a4, 1, 0, 32
	STRING_MOVS h16_a5, a5, 2, 1, 64
	STRING_MOVS h32_a5, a5, 4, 2, 32
	STRING hb_a6, a6, 1
	STOS1 hb_aa, aa, 1
	LODS1 hb_ac, ac, 1
	STRING hb_ae, ae, 1
	.irp sz, 16, 32
	STRING h\sz\()_a7, a7, (\sz / 8)
	STOS1 h\sz\()_ab, ab, (\sz / 8)
	LODS1 h\sz\()_ad, ad, (\sz / 8)
	STRING h\sz\()_af, af, (\sz / 8)
	.endr
	/* IN, OUT */
	.macro IO name, how, imm
	H \name
	.if \imm
	ldrb r1, [GPC], #1
	.else
	ldrh r1, [CPU, #R_DX]
	.endif
	movs r2, #\how
	b.w io_c
	.endm
	/* bytes, when the port needs no look into the TSS (CPL <= IOPL, not V86; real mode has CPL 0): straight to the machine */
	.macro IO8 name, how, imm
	H \name
	.if \imm
	ldrb r1, [GPC], #1
	.else
	ldrh r1, [CPU, #R_DX]
	.endif
	ldr r2, [CPU, #C_fl]
	ldr r3, [CPU, #C_cpl]
	ubfx r12, r2, #12, #2
	tst r2, #0x20000
	bne 5f
	cmp r12, r3
	blo 5f
	CSYNC
	ldr r0, [CPU, #(C_cb + CB_IO)]
	.if \how == 9
	ldrb r2, [CPU, #R_AX]
	ldr r3, [CPU, #(C_cb + CB_W8)]
	blx r3
	.else
	ldr r3, [CPU, #(C_cb + CB_R8)]
	blx r3
	strb r0, [CPU, #R_AX]
	.endif
	b.w io_done
5:	movs r2, #\how
	b.w io_c
	.endm
	IO8 hb_e4, 1, 1
	IO8 hb_e6, 9, 1
	IO8 hb_ec, 1, 0
	IO8 hb_ee, 9, 0
	.irp sz, 16, 32
	IO h\sz\()_e5, (\sz / 8), 1
	IO h\sz\()_e7, (\sz / 8 + 8), 1
	IO h\sz\()_ed, (\sz / 8), 0
	IO h\sz\()_ef, (\sz / 8 + 8), 0
	.endr
io_done:				/* the machine may have changed flags, the slice, lim (vnb386_direct) */
	cmp LIM, #2
	bls.w c_done
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	ldr CNT, [CPU, #C_left]
	ldr LIM, [CPU, #C_lim]
	NEXT
io_c:	CSYNC
	mov r0, CPU
	bl vnb386_h_io
	b.w c_done
	/* IMUL r, r/m (, imm) */
	.macro IMUL sz, opc, imm
	H h\sz\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	b 2f
1:	RMIDX \sz, r3, r2
	LDREG \sz, r1, r3
2:
	.if \imm == 0
	mov r2, r1
	ubfx r3, r0, #3, #3
	LDREG \sz, r1, r3
	.elseif \imm == 1
	ldrsb r2, [GPC], #1
	.else
	IMM \sz, r2
	.endif
	ubfx r3, r0, #3, #3
	.if \sz == 16
	smulbb r1, r1, r2
	mov FRES, r1
	sxth r2, r1
	cmp r2, r1
	.else
	smull r1, r2, r1, r2
	mov FRES, r1
	cmp r2, r1, asr #31
	.endif
	ite ne
	movne FAUX, #0x80000000
	moveq FAUX, #0
	STREG \sz, r1, r3
	NEXT
	.endm
	/* LES LDS LSS LFS LGS */
	.macro LSEG sz, opc, i
	H h\sz\()_\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs.w redo
	EA
	ubfx r3, r0, #3, #3
	mov r12, r1
	lsls r3, r3, #8
	mov r1, r2
	adds r3, r3, #(\i + (\sz / 8) * 16)
	mov r2, r12
	CSYNC
	mov r0, CPU
	bl vnb386_h_lseg
	NEXT
	.endm
	/* BT BTS BTR BTC with an immediate bit number, and with a register one when the operand is a register */
	.macro BT_TAIL sz		/* lr = operand, r2 = bit number, r12 = 0 BT, 1 BTS, 2 BTR, 3 BTC */
	LDH \sz, r1, lr
	movs r3, #1
	lsls r3, r3, r2
	lsr r2, r1, r2
	cmp r12, #2
	it lo
	orrlo r1, r1, r3
	it eq
	biceq r1, r1, r3
	it hi
	eorhi r1, r1, r3
	cmp r12, #0
	beq 55f
	STH \sz, r1, lr
55:	SETCF r2
	NEXT
	.endm
	.macro BT_IMM sz
	H h\sz\()_0fba
	ldrb r0, [GPC], #1
	tst r0, #0x20
	beq.w redo
	cmp r0, #0xc0
	bhs 1f
	tst r0, #0x18
	beq 2f
	EAWP \sz
	mov lr, r1
	b 3f
2:	EARD \sz				/* BT only reads */
	ldrb r2, [GPC], #1
	and r2, r2, #(\sz - 1)
	lsr r2, r1, r2
	SETCF r2
	NEXT
1:	RMIDX \sz, r3, r2
	REGPTR \sz, lr, r3
3:	ldrb r2, [GPC], #1
	ubfx r12, r0, #3, #2
	and r2, r2, #(\sz - 1)
	BT_TAIL \sz
	.endm
	.macro BT_REG sz, opc, op
	H h\sz\()_0f\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EA				/* memory: the bit number is signed and reaches beyond the operand */
	ubfx r3, r0, #3, #3
	.if \sz == 16
	add r3, CPU, r3, lsl #2
	ldrsh r3, [r3]
	asrs r3, r3, #4
	add r1, r1, r3, lsl #1
	.else
	ldr r3, [CPU, r3, lsl #2]
	asrs r3, r3, #5
	add r1, r1, r3, lsl #2
	.endif
	ldr r3, [CPU, #C_asz]
	cbnz r3, 2f
	uxth r1, r1
2:
	.if \op == 0
	RDMEM \sz
	ubfx r3, r0, #3, #3
	LDREG \sz, r2, r3
	and r2, r2, #(\sz - 1)
	lsr r2, r1, r2
	SETCF r2
	NEXT
	.else
	WPTR \sz
	mov lr, r1
	ubfx r3, r0, #3, #3
	LDREG \sz, r2, r3
	and r2, r2, #(\sz - 1)
	b 3f
	.endif
1:	ubfx r3, r0, #3, #3
	LDREG \sz, r2, r3
	and r3, r0, #7
	and r2, r2, #(\sz - 1)
	REGPTR \sz, lr, r3
3:	mov r12, #\op
	BT_TAIL \sz
	.endm
	.macro BSCAN sz, opc, up
	H h\sz\()_0f\opc
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs 1f
	EARD \sz
	b 2f
1:	and r3, r0, #7
	LDREG \sz, r1, r3
2:	cbz r1, 5f
	.if \up
	rbit r1, r1
	clz r1, r1
	.else
	clz r1, r1
	rsb r1, r1, #31
	.endif
	ubfx r3, r0, #3, #3
	STREG \sz, r1, r3
	ZF0
	NEXT
5:	ZF1
	NEXT
	.endm
	H hb_0f20			/* MOV r32, CR0 CR2 CR3 */
	ldr r2, [CPU, #C_cpl]
	ldrb r0, [GPC], #1
	cmp r2, #0
	bne.w redo
	ubfx r3, r0, #3, #3
	and r0, r0, #7
	cmp r3, #3
	beq 3f
	cbz r3, 1f
	cmp r3, #2
	bne.w redo
	ldr r1, [CPU, #C_cr2]
	b 4f
1:	ldr r1, [CPU, #C_cr0]
	b 4f
3:	ldr r1, [CPU, #C_cr3]
4:	str r1, [CPU, r0, lsl #2]
	NEXT
	H hb_0f22			/* MOV CR3, r32 */
	ldr r2, [CPU, #C_cpl]
	ldrb r0, [GPC], #1
	cmp r2, #0
	bne.w redo
	ubfx r3, r0, #3, #3
	and r0, r0, #7
	cmp r3, #3
	bne.w redo
	ldr r1, [CPU, r0, lsl #2]
	mov r0, CPU
	bl vnb386_h_cr3
	ldr r1, [CPU, #C_pcbase]	/* the code page has to be found again */
	subs r0, GPC, r1
	b.w jabs_out
	H hb_d7				/* XLAT */
	ldr r1, [CPU, #R_BX]
	ldrb r2, [CPU, #R_AX]
	ldr r3, [CPU, #C_asz]
	add r1, r1, r2
	ldr r2, [CPU, #C_segD]
	cbnz r3, 1f
	uxth r1, r1
1:	RDMEM 8
	strb r1, [CPU, #R_AX]
	NEXT
	.macro LOOPZ opc, z
	H hb_\opc
	ldr r3, [CPU, #C_asz]
	ldrsb r0, [GPC], #1
	cbz r3, 1f
	ldr r1, [CPU, #R_CX]
	subs r1, r1, #1
	str r1, [CPU, #R_CX]
	b 2f
1:	ldrh r1, [CPU, #R_CX]
	subs r1, r1, #1
	strh r1, [CPU, #R_CX]
	uxth r1, r1
2:	cbz r1, 4f
	.if \z
	cbz FRES, 3f
	.else
	cbnz FRES, 3f
	.endif
4:	NEXT
3:	JREL
	.endm
	LOOPZ e0, 0
	LOOPZ e1, 1
	.macro LDTAB sz			/* LGDT, LIDT; the rest of 0F 01 in C */
	H h\sz\()_0f01
	ldrb r0, [GPC], #1
	cmp r0, #0xc0
	bhs.w redo
	ubfx r3, r0, #4, #2
	cmp r3, #1
	bne.w redo
	EA
	mov r12, r1
	mov r1, r2
	mov r2, r12
	and r3, r0, #8
	adds r3, r3, #(\sz / 8)
	CSYNC
	mov r0, CPU
	bl vnb386_h_ldt
	NEXT
	.endm
	.irp sz, 16, 32
	BSCAN \sz, bc, 1
	BSCAN \sz, bd, 0
	LDTAB \sz
	IMUL \sz, 0faf, 0
	IMUL \sz, 6b, 1
	IMUL \sz, 69, 2
	LSEG \sz, c4, 0
	LSEG \sz, c5, 3
	LSEG \sz, 0fb2, 2
	LSEG \sz, 0fb4, 4
	LSEG \sz, 0fb5, 5
	BT_IMM \sz
	BT_REG \sz, a3, 0
	BT_REG \sz, ab, 1
	BT_REG \sz, b3, 2
	BT_REG \sz, bb, 3
	.endr
	/* Far transfers. Real mode here, for 16-bit operands, when the stack and the vector are plain low RAM: nothing can fault then.
	 * Everything else is C's (label 5). */
	.macro REALCHK fail		/* real mode, CS loaded there (codek = 0: there or in V86 mode); changes r3 */
	ldr r3, [CPU, #C_codek]
	cmp r3, #0
	bne \fail
	ldr r3, [CPU, #C_cr0]
	lsls r3, r3, #31
	bne \fail
	.endm
	.macro RSTACK n, down, fail	/* r2 = host address of the n bytes at SP - n (down) or SP, r1 = their offset, lr = ESP, r3 = spm; changes r12 */
	ldr r3, [CPU, #C_spm]
	ldr lr, [CPU, #R_SP]
	.if \down
	sub r1, lr, #\n
	and r1, r1, r3
	.else
	and r1, lr, r3
	.endif
	movw r12, #(0x10000 - \n)	/* not across the end of the segment */
	cmp r1, r12
	bhi \fail
	ldr r2, [CPU, #(C_SEG_SS + S_HB)]
	cmp r2, #0
	beq \fail
	add r2, r2, r1
	.endm
	.macro RSPSET			/* SP = r1 */
	and r1, r1, r3
	bic lr, lr, r3
	orr lr, lr, r1
	str lr, [CPU, #R_SP]
	.endm
	.macro RCSSET sel		/* cs_put_real(); changes r2, r3 */
	lsl r2, \sel, #4
	movs r3, #0
	str \sel, [CPU, #(C_SEG_CS + S_SEL)]
	str r2, [CPU, #(C_SEG_CS + S_BASE)]
	str r3, [CPU, #(C_SEG_CS + S_HB)]
	movw r3, #0xffff
	str r3, [CPU, #(C_SEG_CS + S_LIMIT)]
	.endm
	.macro RCALL			/* push CS and the EIP at GPC, or fall to 5 */
	RSTACK 4, 1, 5f
	ldr r12, [CPU, #C_pcbase]
	bic lr, lr, r3
	sub r12, GPC, r12
	orr lr, lr, r1
	ldr r3, [CPU, #(C_SEG_CS + S_SEL)]
	str lr, [CPU, #R_SP]
	strh r12, [r2]
	strh r3, [r2, #2]
	.endm
	H h16_9a
	ldr r0, [GPC], #4
	REALCHK 5f
	RCALL
	lsr r1, r0, #16
	uxth r0, r0
	RCSSET r1
	b.w jabs_out
5:	uxth r2, r0
	lsr r1, r0, #16
	movs r3, #(2 + 16)
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_far
	b.w far_done
	H h16_ea
	REALCHK 5f
	ldrh r0, [GPC]
	ldrh r1, [GPC, #2]
	RCSSET r1
	b.w jabs_out
5:	ldrh r2, [GPC], #2
	ldrh r1, [GPC], #2
	movs r3, #2
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_far
	b.w far_done
	.macro RETF16 opc, imm
	H h16_\opc
	REALCHK 5f
	RSTACK 4, 0, 5f
	ldrh r0, [r2]
	ldrh r12, [r2, #2]
	add r1, r1, #4
	.if \imm
	ldrh r2, [GPC]
	add r1, r1, r2
	.endif
	RSPSET
	RCSSET r12
	b.w jabs_out
5:
	.if \imm
	ldrh r2, [GPC]
	.else
	movs r2, #0
	.endif
	movs r1, #2
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_farret
	b.w far_done
	.endm
	RETF16 cb, 0
	RETF16 ca, 1
	H h16_cf
	REALCHK 5f
	RSTACK 6, 0, 5f
	ldrh r12, [r2, #4]		/* new flags: single step, or an interrupt can come in now: C */
	tst r12, #0x100
	bne 5f
	tst r12, #0x200
	beq 1f
	ldrb r0, [CPU, #C_intr]
	cmp r0, #0
	bne 5f
1:	ldrh r0, [r2]
	ldrh r2, [r2, #2]
	add r1, r1, #6
	RSPSET
	mov r1, r2
	RCSSET r1
	ldr r3, [CPU, #C_fl]
	movw r2, #0x7700
	and r2, r2, r12
	bic r3, r3, #0xff00		/* (bits 8-14 are replaced, bit 15 is never set) */
	orr r3, r3, r2
	str r3, [CPU, #C_fl]
	SETARITH r12, r2, r3
	b.w jabs_out
5:	movs r1, #2
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_iret
	b.w far_done
	H h32_9a
	ldr r2, [GPC], #4
	ldrh r1, [GPC], #2
	movs r3, #(4 + 16)
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_far
	b.w far_done
	H h32_ea
	ldr r2, [GPC], #4
	ldrh r1, [GPC], #2
	movs r3, #4
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_far
	b.w far_done
	H h32_cb
	movs r1, #4
	movs r2, #0
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_farret
	b.w far_done
	H h32_ca
	ldrh r2, [GPC]
	movs r1, #4
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_farret
	b.w far_done
	H h32_cf
	movs r1, #4
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_iret
	b.w far_done
	H hb_cd
	REALCHK 5f
	ldr r12, [CPU, #C_idt_base]
	cmp r12, #0			/* the vectors where they always are */
	bne 5f
	RSTACK 6, 1, 5f
	bic lr, lr, r3
	orr lr, lr, r1
	str lr, [CPU, #R_SP]
	ldrb r0, [GPC], #1
	ldr r1, [CPU, #C_mem]
	ldr r12, [r1, r0, lsl #2]	/* the vector: read before the frame is written (it may fall there) */
	GETARITH r0, r1, r3
	ldr lr, [CPU, #C_fl]
	ldr r3, [CPU, #C_pcbase]
	orr r0, r0, lr
	bic lr, lr, #0x300
	sub r3, GPC, r3
	str lr, [CPU, #C_fl]
	ldr r1, [CPU, #(C_SEG_CS + S_SEL)]
	strh r0, [r2, #4]
	strh r3, [r2]
	strh r1, [r2, #2]
	movs r1, #0
	strb r1, [CPU, #C_trap]
	uxth r0, r12
	lsr r12, r12, #16
	RCSSET r12
	b.w jabs_out
5:	ldrb r1, [GPC], #1
	FARSET
	CSYNC
	mov r0, CPU
	bl vnb386_h_int
	b.w far_done
string_c:
	CSYNC
	mov r0, CPU
	bl vnb386_h_string
	ldr FRES, [CPU, #C_res]
	ldr FAUX, [CPU, #C_aux]
	NEXT
	.ltorg

/* ================================================================== tables */
	.section .rodata.vnb386_fast, "a", %progbits
	.balign 4
	.macro OPTAB pfx, shared
	.irp hi, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, a, b, c, d, e, f
	.irp lo, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, a, b, c, d, e, f
	.ifdef \pfx\hi\()\lo
	.word \pfx\hi\()\lo
	.else
	.ifdef \shared\hi\()\lo
	.word \shared\hi\()\lo
	.else
	.word redo
	.endif
	.endif
	.endr
	.endr
	.endm
	.global optab16
optab16:	OPTAB h16_, hb_
optab32:	OPTAB h32_, hb_
optab0f16:	OPTAB h16_0f, hb_0f
optab0f32:	OPTAB h32_0f, hb_0f
/* reading, writing, offset only: 192 words each (modrm below C0) */
	.macro EAROW kind, sz, mod
	.rept 8
	.word e\kind\sz\()_\mod\()_0, e\kind\sz\()_\mod\()_1, e\kind\sz\()_\mod\()_2, e\kind\sz\()_\mod\()_3
	.word e\kind\sz\()_\mod\()_4, e\kind\sz\()_\mod\()_5, e\kind\sz\()_\mod\()_6, e\kind\sz\()_\mod\()_7
	.endr
	.endm
	.macro EATAB name, sz, kinds:vararg
	.global \name
\name:
	.irp kind, \kinds
	EAROW \kind, \sz, 0
	EAROW \kind, \sz, 1
	EAROW \kind, \sz, 2
	.endr
	.endm
	EATAB ea_p16, 16, pr, pw, o
	EATAB ea_p32, 32, pr, pw, o
	EATAB ea_r16, 16, rr, rr, o
