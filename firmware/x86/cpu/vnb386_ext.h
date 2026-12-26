/* vnb386_ext.h: what this core offers beyond ../include/i386.h */
#ifndef VNB386_EXT_H
#define VNB386_EXT_H
#include "i386.h"
/* EIP of the instruction that is running (inside an I/O, memory or interrupt callback), else of the next one; *cs, if
 * not NULL, gets the CS selector. Costs the interpreter nothing: it is worked out here. */
u32 vnb386_current_ip(CPUI386 *cpu, u32 *cs);
/* From now on the physical addresses pa .. pa + len - 1 (whole pages) are plain memory at host: the core reads and writes
 * there itself, at the speed of RAM, and calls iomem_* for them no more. len = 0 takes the stretch away again. One stretch.
 * For device memory that needs no emulation for the time being (a frame buffer in a flat mode). May be called from a device
 * callback; it empties the TLB, so do not call it for nothing. */
void vnb386_direct(CPUI386 *cpu, u32 pa, u32 len, u8 *host);
/* Nothing answers at the physical addresses pa .. pa + len - 1 (whole pages inside the guest's memory): reads give ones, writes are lost.
 * For the free stretch between the video BIOS and the BIOS, where EMM386 and Windows look for a place: RAM there means "taken" to them.
 * Fills that part of the guest's memory with FFh; the caller keeps it so. len = 0: as before. One stretch. */
void vnb386_hole(CPUI386 *cpu, u32 pa, u32 len);
/* Bytes written to a device's memory that need no call (memwin.h); only fast.S makes use of it. NULL: every write is a call. */
#include "memwin.h"
void vnb386_win(CPUI386 *cpu, const memwin_t *w);
/* The 80387 (only in builds with VNB386_FPU=1; it is there for the guest after cpui386_enable_fpu()). fn is called when an
 * unmasked exception raises the FPU's error line: a PC sets IRQ 13. The FPU instructions that wait then stand still until
 * vnb386_fpu_ready() (the guest wrote port F0h) or until the error is cleared. Without fn: interrupt 16. */
void vnb386_fpu_irq(CPUI386 *cpu, void (*fn)(void *), void *ctx);
void vnb386_fpu_ready(CPUI386 *cpu);
void vnb386_fpu_reset(CPUI386 *cpu);	/* port F1h: as FNINIT */
const u32 *vnb386_fpu_ops(CPUI386 *cpu);	/* where the FPU instructions run so far are counted */
#endif
