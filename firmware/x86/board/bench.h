/* bench.h: shared by the board firmware (main.c), the core modules (mod.c) and the recording packer (pack.c) */
#ifndef BENCH_H
#define BENCH_H
#include <stdint.h>
#define PAK_MAGIC 0x344b4150u
typedef struct { uint32_t magic, memsize, slices, ncp, npages, stream, streamlen, pad; } Pak;
typedef struct { uint32_t slice, insn, off, reghash, memhash; } Cp;	/* checkpoint: state before that slice */

/* On-chip RAM (520 KB): the firmware itself stays below MOD_BSS (checked by build.sh) */
#define MOD_BSS   0x20010000u	/* 8 KB: a module's own data */
#define MOD_TEXT  0x20012000u	/* 168 KB: a module's code in RAM */
#define STATE_DEF 0x2003c000u	/* 16 KB: CPU state and TLB */
#define FREE_RAM  0x20040000u	/* 256 KB: guest memory in RAM, page cache */
#define FREE_END  0x20080000u
/* Flash: modules at MOD_FLASH + n * MOD_SLOT, then the recordings */
#define MOD_FLASH 0x10100000u
#define MOD_SLOT  0x00020000u
#define MOD_MAX   16

#define MOD_MAGIC 0x36384d56u
#ifndef __ASSEMBLER__
#include "i386.h"
typedef struct {			/* first thing in a module */
	uint32_t magic;
	uint32_t hot_lma, hot_vma, hot_len;	/* copied to RAM before use; len 0 = nothing */
	uint32_t bss, bss_end;
	CPUI386 *(*create)(void *state, char *mem, uint32_t memsize, CPU_CB **cb);
	void (*step)(CPUI386 *, int);
	void (*raise_irq)(CPUI386 *);
	long (*get_cycle)(CPUI386 *);
	void (*get_state)(CPUI386 *, CPUI386_State *);
	bool (*load_seg)(CPUI386 *, int, int);
	void (*set_gpr)(CPUI386 *, int, u32);
	uint32_t (*save)(CPUI386 *, void *);	/* CPU state without the TLB; returns its size */
	void (*restore)(CPUI386 *, const void *);	/* ... and empties the TLB; same layout in every module */
	void (*sync)(CPUI386 *);		/* write everything the module caches back to guest memory (may be NULL) */
	uint32_t *(*stats)(CPUI386 *);		/* 8 words of its own counts (may be NULL) */
	char name[64];
} ModHdr;
#endif
#endif
