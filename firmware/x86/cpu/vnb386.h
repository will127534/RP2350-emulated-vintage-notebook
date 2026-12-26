/* vnb386.h: private state and helpers of the vnb386 CPU core (see README.md for the design).
 * Public interface: ../include/i386.h */
#ifndef VNB386_H
#define VNB386_H

#include "i386.h"
#include "memwin.h"
#include "vnb386_ext.h"
#include <setjmp.h>
#include <stddef.h>
typedef uint64_t u64;

/* ---- build options ---- */
#ifndef VNB386_STRICT		/* 1: segment limits, types and privilege are checked as a 386 does; */
#define VNB386_STRICT 0		/* 0: only what tiny386 checks (needed for the lockstep comparison)  */
#endif
#ifndef VNB386_THREADED		/* 1: every handler ends in its own dispatch; 0: one shared dispatch (smaller) */
#define VNB386_THREADED 1
#endif
#ifndef VNB386_TLB_BITS		/* entries per privilege level = 1 << this; 16 bytes each on the target */
#define VNB386_TLB_BITS 8
#endif
#ifndef VNB386_TRAP		/* 1: single step (TF -> #DB); 0: TF is only stored, as in tiny386 */
#define VNB386_TRAP 1
#endif
#ifndef VNB386_HOT		/* section attribute for the interpreter loop, e.g. __not_in_flash */
#define VNB386_HOT
#endif
#ifndef VNB386_FPU		/* 1: the 80387 (fpu387.inc) is built in; it answers only after cpui386_enable_fpu() */
#define VNB386_FPU 0
#endif
#ifndef VNB386_ASM		/* 1: the loop is fast.S (Thumb-2, Cortex-M33); the C loop then runs single instructions for it */
#define VNB386_ASM 0
#endif
#if VNB386_ASM && VNB386_STRICT
#error "fast.S has no segment limit checks: build STRICT without VNB386_ASM"
#endif

#define STRICT	  VNB386_STRICT
#define INLINE	  static inline __attribute__((always_inline))
#define NOINL	  static __attribute__((noinline))
#define COLD	  static __attribute__((noinline, cold))
#define NORET	  __attribute__((noreturn))
#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

/* Unaligned little-endian access. Packed, so the compiler never merges two of them into an LDRD/LDM,
 * which would trap on the Cortex-M33 at an odd address. */
typedef struct __attribute__((packed, may_alias)) { u16 v; } P16;
typedef struct __attribute__((packed, may_alias)) { u32 v; } P32;
#define LD16(p)	  (((const P16 *)(p))->v)
#define LD32(p)	  (((const P32 *)(p))->v)
#define ST16(p,x) (((P16 *)(p))->v = (x))
#define ST32(p,x) (((P32 *)(p))->v = (x))

enum { ES, CS, SS, DS, FS, GS, LDT, TR };
enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { X_DE = 0, X_DB, X_BP = 3, X_OF, X_BR, X_UD, X_NM, X_DF, X_TS = 10, X_NP, X_SS, X_GP, X_PF, X_MF = 16 };
enum { F_CF = 1, F_PF = 4, F_AF = 0x10, F_ZF = 0x40, F_SF = 0x80, F_TF = 0x100, F_IF = 0x200, F_DF = 0x400,
       F_OF = 0x800, F_IOPL = 0x3000, F_NT = 0x4000, F_RF = 0x10000, F_VM = 0x20000,
       F_ARITH = F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF };
#define CR0_PE 1u
#define CR0_TS 8u
#define CR0_ET 0x10u
#define CR0_WP 0x10000u
#define CR0_PG 0x80000000u

/* Descriptor attributes: bits 8-23 of the second descriptor word */
enum { A_TYPE = 0xf, A_RW = 2, A_DOWN = 4, A_CONF = 4, A_CODE = 8, A_S = 0x10, A_P = 0x80, A_BIG = 0x4000, A_G = 0x8000 };
#define A_DPL(a) (((a) >> 5) & 3)

typedef struct {
	u32 base;
	u32 rtop, wtop;		/* an access at off..off+n-1 needs no further check if off+n-1 < top; 0 = always check */
	u32 limit;
	u32 attr;
	u32 sel;
	u8 *hb;			/* real mode: host address of offset 0 when all 64 KB lie in low RAM, else (or not worked out yet) NULL; stale in the other modes */
	/* only in seg[SS]: the stack page last written. Offsets wo .. wo + wn - 1 lie at wh + offset and may be written; wn = 0:
	 * nothing known. Dropped (STK_DROP) by a flush of the TLB, by every change of the privilege level, of SS and of the mode. */
	u32 wo, wn;
	uintptr_t wh;
} Seg;

/* TLB: one entry per linear page and privilege level. A tag is the linear page NUMBER when the page can be used
 * directly (host address = add + linear address); with TAG_SLOW added the page is a device's or lies beyond RAM, and
 * add + linear address is the physical one. TAG_NONE never matches. 16 bytes, so that indexing is one shifted add. */
typedef struct {
	u32 rtag, wtag;
	uintptr_t add;
#if UINTPTR_MAX == 0xffffffffu
	u32 unused;
#endif
} Tlb;
#define TLB_N	 (1u << VNB386_TLB_BITS)
#define TAG_SLOW 0x100000u
#define TAG_NONE 0xffffffffu
#define PN(la)	 ((la) >> 12)
/* Second level: entries thrown out of the first, one table for both privilege levels. key = generation | 1 for user: a flush only
 * counts the generation on. The index mixes in high bits, because the first level's do not: the VMM of enhanced-mode Windows
 * (80000000h up) and the first megabyte of its VMs take turns in the same entries there. 16 bytes each on the target. */
#ifndef VNB386_L2_BITS
#define VNB386_L2_BITS 7
#endif
#define L2_N	 (1u << VNB386_L2_BITS)
#define L2I(pn)	 (((pn) ^ ((pn) >> 8) ^ ((pn) >> 12)) & (L2_N - 1))
typedef struct { u32 rtag, wtag; uintptr_t add; u32 key; } L2e;
#define PAGE(la) ((la) & ~0xfffu)

#ifndef VNB386_DC_BITS		/* remembered descriptor places = 1 << this, 8 bytes each */
#define VNB386_DC_BITS 5
#endif
#define DC_N	 (1u << VNB386_DC_BITS)

#if VNB386_FPU
struct Fpu387 {				/* fpu387.inc */
	u64 m[8];			/* the registers, by physical number */
	u16 se[8];
	u16 cw, sw;			/* sw without TOP */
	u8 top, used;			/* used: bit i = register i is not empty */
	u8 on, busy;			/* busy: an error holds the BUSY line until port F0h is written */
	u16 fcs, fds, fop, ex;		/* ex: the running instruction's exceptions, bits as in sw */
	u32 fip, fdp;
	u32 ops;			/* instructions so far, for status lines */
	void (*irq)(void *);
	void *irq_ctx;
};
#endif
struct CPUI386 {
	union { u32 d; u16 w; u8 b[4]; } r[8];	/* must stay first: 8-bit registers are found by byte offset */

	/* flags: see "flags" in vnb386.c */
	u32 res, aux;
	u32 fl;				/* the other flags; the six arithmetic bits are always 0 in here */

	/* where the instruction bytes come from */
	const u8 *pcbase;		/* host address that EIP 0 would have in the current page */
	const u8 *page;			/* where a jump may go directly: pgsize bytes from here (cut where a 16-bit EIP would */
	u32 pgsize;			/* wrap); pgsize 0: running from fbuf. A page, or a longer stretch: see code_at() */
	const u8 *pc0;			/* start of the running instruction; NULL: ip holds it */
	const u8 *pcx;			/* pc after an operand's address bytes, from moffs() */
	const u8 *lim;
	u32 cp_la;			/* linear address of the cached code page, 1 = none */
	const u8 *cp_host;
	int left;			/* instructions left in this slice */

	Tlb *tlb;			/* tlbs or tlbu, by CPL */
	u32 asz, dasz;			/* 0: 16-bit addressing, 32: 32-bit; for this instruction, by default */
	Seg *segD, *segS;		/* the segments DS: and SS: based operands use (a prefix replaces both) */
	u32 rep;			/* 0, 1 = F3, 2 = F2 */
	bool by_host;			/* STRICT: the host loads a segment register, no privilege checks */
	u32 spm;			/* stack pointer mask */
	u32 eipm;			/* mask after relative jumps */
	u32 cpl;
	u32 codek;			/* (second descriptor word & 0xfc00) of a plain code segment of this level (present, nonconforming, DPL = CPL);
					 * 0 in real and V86 mode: matches nothing. Set with CPL */
	u32 segok;			/* bit i: seg_load() may take its short way for segment i: ES DS FS GS, 0 whenever codek is 0 */
	Seg seg[8];

	bool halt, intr;
	bool trap;			/* TF was set when the running instruction began: #DB after it */
	u32 ip, next_ip;
	unsigned long cyc_end;		/* cycle count when left reaches 0 */

	u8 *mem;
	u32 mem_last;
	u32 ram_end;			/* end of the last whole page of RAM that is_io() cannot claim */
	const u8 *ram_lim;		/* `lim' of a stretch that goes up to there */
	u32 low_max;			/* a segment with a base below this has its 64 KB (and 16 bytes) below A0000, in RAM */
	CPU_CB cb;

	u32 cr0, cr2, cr3, dr[8];
	u32 gdt_base, gdt_limit, idt_base, idt_limit;
	u32 flmask;
	int gen;

	int excno;
	u32 excerr;
	jmp_buf *jb;

	u32 dir_pa, dir_len;		/* vnb386_direct(): these physical addresses are plain memory at dir_host */
	u8 *dir_host;
	u32 hole_pa, hole_len;		/* vnb386_hole(): nothing answers at these physical addresses */
	const memwin_t *win;		/* vnb386_win(): bytes that fast.S may write into a device's memory by itself */
	const void *ea_tab, *ea_tabw;	/* fast.S: the address routines for this instruction's address size, for reading and writing */
	const void *ea16, *ea32;	/* ea_tab for either size: real mode has its own for 16 bits */
	u32 asm_v;			/* fast.S: a value kept across a push */
	int miss_at;			/* fast.S: `left' at the last TLB miss */
	struct { u32 pa[4]; u32 val; u8 mode; } rmw;	/* a read-modify-write that has no direct pointer */
	u8 fbuf[48];			/* an instruction that crosses a page */

	/* Where descriptors lie in host memory, by selector (all 16 bits). Only the place is remembered: the 8 bytes are read
	 * every time. dc_flush() when GDTR, LDTR or a translation changes; filled in protected mode only, never with a null
	 * selector; dc0 is the place of GDT entry 0. */
	struct { u32 sel; const u8 *h; } dc[DC_N];
	const u8 *dc0;
	u32 dcmap;			/* bit i: dc[i] has been filled since the last dc_flush() */

	u32 l2gen;			/* even, never 0 */
	u8 *pd;				/* the page directory in host memory; NULL: paging off, or not simply in RAM */
	u32 l2key;			/* l2gen | 1 at CPL 3: what fast.S looks for */
	u32 tlbmap[2 * TLB_N / 32];	/* bit i: entry i of tlbs (then of tlbu) has been filled since the last flush */
	L2e l2[L2_N];
	Tlb tlbs[TLB_N], tlbu[TLB_N];
#if VNB386_FPU
	struct Fpu387 fpu;		/* at the end, so that nothing else moves */
#endif
};

#define STK_DROP(cpu) ((cpu)->seg[SS].wn = 0)
#define HAS_ERRCODE(v) ((v) == X_DF || ((v) >= X_TS && (v) <= X_PF))

#endif
