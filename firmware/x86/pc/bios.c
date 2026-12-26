/* bios.c : vnb386's own BIOS. The guest side is the few bytes of ROM below; the work is done here, on the host, when the
 * ROM writes to one of the ports from PC_BIOS_PORT up (one for each service). The port write happens inside a guest instruction, so everything here must be finished
 * when it returns; what cannot be finished (a page not present, a key not there yet) is handed back to the ROM, which
 * makes the page come in or halts, and asks again. No register and no memory is changed before all is known to be
 * reachable.
 *
 * Contract between a service and its ROM stub, by the live flags after the OUT:
 *   ZF=1        done (the flags the caller sees were written into the INT frame; the stub does IRET)
 *   ZF=0 CF=0   "touch": call COMMON, which touches the address it then gets in DS:SI, and ask again
 *   ZF=0 CF=1   "wait": call COMMON, which does STI, HLT, and ask again */
#include "pc_int.h"
#include <stddef.h>

typedef int64_t s64;
enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { ES, CS, SS, DS };
enum { F_CF = 1, F_ZF = 0x40, F_IF = 0x200, F_VM = 0x20000 };
enum { TOUCH, WAIT, DONE, DONE_C };

/* ---- the services; the port is PC_BIOS_PORT + this ---- */
enum { SV_10, SV_13, SV_14, SV_15, SV_16, SV_17, SV_1A, SV_TOUCH, SV_09, SV_74, SV_19, SV_POST, SV_COUNT };
#define P(sv) (PC_BIOS_PORT + (sv))
typedef char ports_fit[SV_COUNT == PC_BIOS_PORTS && PC_BIOS_PORT + PC_BIOS_PORTS <= 0x100 ? 1 : -1];

/* ---- ROM: slots of 16 bytes from F000:E000 ---- */
#define ROM_BASE 0xE000
enum {
	SL_10, SL_13, SL_14, SL_15, SL_16, SL_17, SL_1A, SL_40,	/* plain service stubs */
	SL_IRET, SL_11, SL_12,
	SL_75 = 0x0b, SL_IRQ7 = 0x0e,
	SL_COMMON = 0x0c, SL_08 = 0x10, SL_18 = 0x14, SL_09 = 0x18, SL_74 = 0x20, SL_70 = 0x24, SL_EOI1 = 0x26, SL_EOI2 = 0x27,
	SL_19 = 0x28, SL_POST = 0x2a, SL_DATA = 0x30, SL_END = 0x40,
	SL_BEL = 0x40,		/* 4 slots; only with PC_SOUND */
	SL_APM = 0x44		/* only with PC_APM */
};
#define OFF(slot) (ROM_BASE + (slot) * 16)
#define LH(x) (u8)(x), (u8)((x) >> 8)
#define CALL_COMMON(at) 0xe8, LH(OFF(SL_COMMON) - (at) - 3)	/* call near; `at` = offset of the call itself */

#define SVC(slot, sv)								\
	/* 0 */ 0xe6, P(sv),	/* L:  out P,al            */	\
	/* 2 */ 0x75, 0x01,		/*     jnz +1              */	\
	/* 4 */ 0xcf,			/*     iret                */	\
	/* 5 */ CALL_COMMON(OFF(slot) + 5),	/* call COMMON     */	\
	/* 8 */ 0xeb, 0xf6		/*     jmp L               */

static const u8 r10[] = { SVC(SL_10, SV_10) }, r13[] = { SVC(SL_13, SV_13) }, r14[] = { SVC(SL_14, SV_14) },
	r15[] = { SVC(SL_15, SV_15) }, r16[] = { SVC(SL_16, SV_16) }, r17[] = { SVC(SL_17, SV_17) }, r1a[] = { SVC(SL_1A, SV_1A) },
	r40[] = { SVC(SL_40, SV_13) };
static const u8 r_iret[] = { 0xcf };
static const u8 r11[] = {
	0x1e,				/* push ds       */
	0xb8, 0x40, 0x00,		/* mov ax,40h    */
	0x8e, 0xd8,			/* mov ds,ax     */
	0xa1, 0x10, 0x00,		/* mov ax,[10h]  */
	0x1f, 0xcf			/* pop ds; iret  */
};
static const u8 r12[] = { 0x1e, 0xb8, 0x40, 0x00, 0x8e, 0xd8, 0xa1, 0x13, 0x00, 0x1f, 0xcf };	/* the same with [13h] */

static const u8 r_common[] = {
	/* 0 */ 0x72, 0x11,		/*     jc wait (19)        */
	/* 2 */ 0x1e, 0x56,		/*     push ds; push si    */
	/* 4 */ 0xe6, P(SV_TOUCH),		/*     out P,al    host: DS:SI = the address, ZF = will be written */
	/* 6 */ 0x75, 0x05,		/*     jnz rd (13)         */
	/* 8 */ 0x80, 0x0c, 0x00,	/*     or byte [si],0      */
	/* 11 */ 0xeb, 0x03,		/*     jmp +3 (16)         */
	/* 13 */ 0xf6, 0x04, 0x00,	/* rd: test byte [si],0    */
	/* 16 */ 0x5e, 0x1f, 0xc3,	/*     pop si; pop ds; ret */
	/* 19 */ 0xfb, 0xf4, 0xc3	/* wait: sti; hlt; ret     */
};
/* IRQ 0: the tick. Real guest code, no host call: it must work on the virtual timer and the memory of a Windows VM */
static const u8 r08[] = {
	/* 0 */ 0x1e, 0x50, 0x52,	/*     push ds; push ax; push dx */
	/* 3 */ 0xb8, 0x40, 0x00,	/*     mov ax,40h          */
	/* 6 */ 0x8e, 0xd8,		/*     mov ds,ax           */
	/* 8 */ 0x66, 0xff, 0x06, 0x6c, 0x00,				/* inc dword [6Ch]            */
	/* 13 */ 0x66, 0x81, 0x3e, 0x6c, 0x00, 0xb0, 0x00, 0x18, 0x00,	/* cmp dword [6Ch],1800B0h    */
	/* 22 */ 0x72, 0x0b,		/*     jb +11 (35)         */
	/* 24 */ 0x66, 0x83, 0x26, 0x6c, 0x00, 0x00,			/* and dword [6Ch],0          */
	/* 30 */ 0xc6, 0x06, 0x70, 0x00, 0x01,				/* mov byte [70h],1  midnight */
	/* 35 */ 0xcd, 0x1c,		/*     int 1Ch             */
	/* 37 */ 0xb0, 0x20, 0xe6, 0x20,/*     mov al,20h; out 20h,al */
	/* 41 */ 0x5a, 0x58, 0x1f, 0xcf	/*     pop dx; pop ax; pop ds; iret */
};
/* IRQ 1: read the code, INT 15h/4Fh, the host puts the key into the buffer; AL = what is left to do */
static const u8 r09[] = {
	/* 0 */ 0x50,			/*     push ax             */
	/* 1 */ 0xe4, 0x60,		/*     in al,60h           */
	/* 3 */ 0xb4, 0x4f, 0xf9,	/*     mov ah,4Fh; stc     */
	/* 6 */ 0xcd, 0x15,		/*     int 15h             */
	/* 8 */ 0x73, 0x0d,		/*     jnc eoi (23)        */
	/* 10 */ 0xe6, P(SV_09),		/* L:  out P,al            */
	/* 12 */ 0x74, 0x05,		/*     jz done (19)        */
	/* 14 */ CALL_COMMON(OFF(SL_09) + 14),
	/* 17 */ 0xeb, 0xf7,		/*     jmp L               */
	/* 19 */ 0x84, 0xc0,		/* done: test al,al        */
	/* 21 */ 0x75, 0x06,		/*     jnz more (29)       */
	/* 23 */ 0xb0, 0x20, 0xe6, 0x20,/* eoi: mov al,20h; out 20h,al */
	/* 27 */ 0x58, 0xcf,		/*     pop ax; iret        */
	/* 29 */ 0x3c, 0x02,		/* more: cmp al,2          */
	/* 31 */ 0x72, 0x1c,		/*     jb break (61)       */
	/* 33 */ 0x74, 0x1e,		/*     je print (65)       */
	/* 35 */ 0x3c, 0x04,		/*     cmp al,4            */
	/* 37 */ 0x74, 0x22,		/*     je restart (73)     */
	/* 39 */ 0xb0, 0x20, 0xe6, 0x20,/*     Pause: mov al,20h; out 20h,al */
	/* 43 */ 0x1e, 0xb8, 0x40, 0x00, 0x8e, 0xd8,			/* push ds; mov ax,40h; mov ds,ax */
	/* 49 */ 0xfb, 0xf4,		/* p:  sti; hlt            */
	/* 51 */ 0xf6, 0x06, 0x18, 0x00, 0x08,				/* test byte [18h],8          */
	/* 56 */ 0x75, 0xf7,		/*     jnz p               */
	/* 58 */ 0x1f, 0x58, 0xcf,	/*     pop ds; pop ax; iret */
	/* 61 */ 0xcd, 0x1b,		/* break: int 1Bh          */
	/* 63 */ 0xeb, 0xd6,		/*     jmp eoi             */
	/* 65 */ 0xb0, 0x20, 0xe6, 0x20,/* print: mov al,20h; out 20h,al */
	/* 69 */ 0xcd, 0x05,		/*     int 5               */
	/* 71 */ 0x58, 0xcf,		/*     pop ax; iret        */
	/* 73 */ 0xfa, 0xf4, 0xeb, 0xfc	/* restart: cli; hlt; jmp restart  (the reset comes from outside) */
};
#define EBDA_MOUSE 0x22			/* far pointer, flags 1, flags 2, packet: the usual places in the EBDA */
/* IRQ 12: the host gathers the bytes; when a packet is complete it returns CF and the four words for the caller's handler */
static const u8 r74[] = {
	/* 0 */ 0x06, 0x1e, 0x60,	/*     push es; push ds; pusha */
	/* 3 */ 0xe4, 0x64,		/*     in al,64h           */
	/* 5 */ 0xa8, 0x20,		/*     test al,20h         */
	/* 7 */ 0x74, 0x18,		/*     jz eoi (33)         */
	/* 9 */ 0xe4, 0x60,		/*     in al,60h           */
	/* 11 */ 0xe6, P(SV_74),		/* L:  out P,al            */
	/* 13 */ 0x74, 0x05,		/*     jz done (20)        */
	/* 15 */ CALL_COMMON(OFF(SL_74) + 15),
	/* 18 */ 0xeb, 0xf7,		/*     jmp L               */
	/* 20 */ 0x73, 0x0b,		/* done: jnc eoi (33)      */
	/* 22 */ 0x50, 0x53, 0x51, 0x52,/*     push ax, bx, cx, dx: status, x, y, z */
	/* 26 */ 0xff, 0x1e, LH(EBDA_MOUSE),				/* call far [22h]  (DS = EBDA) */
	/* 30 */ 0x83, 0xc4, 0x08,	/*     add sp,8            */
	/* 33 */ 0xb0, 0x20, 0xe6, 0xa0, 0xe6, 0x20,			/* eoi: mov al,20h; out A0h,al; out 20h,al */
	/* 39 */ 0x61, 0x1f, 0x07, 0xcf	/*     popa; pop ds; pop es; iret */
};
static const u8 r70[] = {		/* IRQ 8: read register C, INT 4Ah if it was the alarm, end of interrupt */
	/* 0 */ 0x50,			/*     push ax             */
	/* 1 */ 0xb0, 0x0c, 0xe6, 0x70, 0xe4, 0x71,			/* mov al,0Ch; out 70h,al; in al,71h */
	/* 7 */ 0xa8, 0x20, 0x74, 0x02,	/*     test al,20h; jz +2  */
	/* 11 */ 0xcd, 0x4a,		/*     int 4Ah             */
	/* 13 */ 0xb0, 0x20, 0xe6, 0xa0, 0xe6, 0x20,			/* mov al,20h; out A0h,al; out 20h,al */
	/* 19 */ 0x58, 0xcf		/*     pop ax; iret        */
};
static const u8 r_irq7[] = {		/* IRQ 7: no end of interrupt when it is a false one (bit 7 not in service) */
	/* 0 */ 0x50, 0xb0, 0x0b, 0xe6, 0x20, 0xe4, 0x20,		/* push ax; mov al,0Bh; out 20h,al; in al,20h */
	/* 7 */ 0xa8, 0x80, 0x74, 0x04,	/*     test al,80h; jz +4  */
	/* 11 */ 0xb0, 0x20, 0xe6, 0x20, 0x58, 0xcf			/* mov al,20h; out 20h,al; pop ax; iret */
};
static const u8 r_eoi1[] = { 0x50, 0xb0, 0x20, 0xe6, 0x20, 0x58, 0xcf };		/* any other IRQ of the first controller */
static const u8 r_eoi2[] = { 0x50, 0xb0, 0x20, 0xe6, 0xa0, 0xe6, 0x20, 0x58, 0xcf };	/* ... of the second */
static const u8 r75[] = {		/* IRQ 13, an error of the coprocessor: release it, end of interrupt, INT 2 as on the first PC */
	/* 0 */ 0x50, 0x30, 0xc0, 0xe6, 0xf0,				/* push ax; xor al,al; out F0h,al */
	/* 5 */ 0xb0, 0x20, 0xe6, 0xa0, 0xe6, 0x20,			/* mov al,20h; out A0h,al; out 20h,al */
	/* 11 */ 0x58, 0xcd, 0x02, 0xcf	/*     pop ax; int 2; iret */
};
static const u8 r19[] = {
	/* 0 */ 0xe6, P(SV_19),		/* L:  out P,al    host: boot sector to 0:7C00, registers set */
	/* 2 */ 0x74, 0x05,		/*     jz +5 (9)           */
	/* 4 */ CALL_COMMON(OFF(SL_19) + 4),
	/* 7 */ 0xeb, 0xf7,		/*     jmp L               */
	/* 9 */ 0x72, 0x05,		/*     jc none (16)        */
	/* 11 */ 0xea, 0x00, 0x7c, 0x00, 0x00,				/* jmp 0000:7C00 */
	/* 16 */ 0xcd, 0x18,		/* none: int 18h           */
	/* 18 */ 0xeb, 0xec		/*     jmp L               */
};
static const u8 msg18[] = "No system on the disks. Press a key to try again.\r\n";
static const u8 r18[] = {
	/* 0 */ 0xbe, LH(OFF(SL_DATA) + 0x60),				/* mov si,msg18 */
	/* 3 */ 0x2e, 0xac,		/* n:  cs: lodsb           */
	/* 5 */ 0x84, 0xc0,		/*     test al,al          */
	/* 7 */ 0x74, 0x09,		/*     jz key (18)         */
	/* 9 */ 0xb4, 0x0e, 0xbb, 0x07, 0x00,				/* mov ah,0Eh; mov bx,7 */
	/* 14 */ 0xcd, 0x10,		/*     int 10h             */
	/* 16 */ 0xeb, 0xf1,		/*     jmp n               */
	/* 18 */ 0x30, 0xe4, 0xcd, 0x16,/* key: xor ah,ah; int 16h */
	/* 22 */ 0xcd, 0x19, 0xeb, 0xfe	/*     int 19h; jmp $      */
};
static const u8 r_post[] = {
	/* 0 */ 0xfa, 0xfc,		/*     cli; cld            */
	/* 2 */ 0x31, 0xc0, 0x8e, 0xd0,	/*     xor ax,ax; mov ss,ax */
	/* 6 */ 0xbc, 0x00, 0x7c,	/*     mov sp,7C00h        */
	/* 9 */ 0xe6, P(SV_POST),		/*     out P,al    host: the whole power-on work (AX = 0) */
	/* 11 */ 0x72, 0x26,		/*     jc resume (51)      */
	/* 13 */ 0x75, 0x05,		/*     jnz novga (20)      */
	/* 15 */ 0x9a, 0x03, 0x00, 0x00, 0xc0,				/* call C000:0003 */
	/* 20 */ 0xfb,			/* novga: sti              */
	/* 21 */ 0xb8, 0x03, 0x00, 0xcd, 0x10,				/* mov ax,3; int 10h */
	/* 26 */ 0xb8, 0x00, 0xba,	/* L:  mov ax,BA00h        */
	/* 29 */ 0xe6, P(SV_POST),		/*     out P,al    host: the start-up screen. AL = its next character; CF: finished; ZF: wait for a tick */
	/* 31 */ 0x72, 0x0e,		/*     jc boot (47)        */
	/* 33 */ 0x74, 0x09,		/*     jz pause (44)       */
	/* 35 */ 0xb4, 0x0e, 0xbb, 0x07, 0x00,				/* mov ah,0Eh; mov bx,7 */
	/* 40 */ 0xcd, 0x10,		/*     int 10h             */
	/* 42 */ 0xeb, 0xee,		/*     jmp L               */
	/* 44 */ 0xf4,			/* pause: hlt              */
	/* 45 */ 0xeb, 0xeb,		/*     jmp L               */
	/* 47 */ 0xcd, 0x19,		/* boot: int 19h           */
	/* 49 */ 0xeb, 0xfe,		/*     jmp $               */
	/* 51 */ 0xff, 0x2e, 0x67, 0x04	/* resume: jmp far [467h]  (DS = 0) */
};
static const u8 r_reset[] = {		/* F000:FFF0. The date has two digits for the year: of 26 Norton SI makes 1926. The true year is kept all the same */
	0xea, LH(OFF(SL_POST)), 0x00, 0xf0, '1', '2', '/', '2', '5', '/', '2', '6', 0x00, 0xfc, 0x00
};
/* tables, from SL_DATA: +0 INT 15h/C0h, +10h diskette (INT 1Eh), +20h and +30h fixed disks (INT 41h, 46h: filled in), +60h text */
static const u8 t_config[] = { 8, 0, 0xfc, 0x01, 0x00, 0x74, 0, 0, 0, 0 };	/* AT; two PICs, clock, INT 15h/4Fh, EBDA */
static const u8 t_floppy[] = { 0xdf, 0x02, 0x25, 0x02, 18, 0x1b, 0xff, 0x6c, 0xf6, 0x0f, 0x08 };

#if PC_SOUND
/* In front of the VGA BIOS's INT 10h, which has no beep: AX = 0E07h sounds the speaker, 896 Hz for 0.2 s (int19() puts it there) */
static const u8 r_bel[] = {
	/* 0 */ 0x3d, 0x07, 0x0e,	/*     cmp ax,0E07h        */
	/* 3 */ 0x74, 0x05,		/*     je +5 (10)          */
	/* 5 */ 0xea, 0, 0, 0, 0,	/*     jmp far the VGA BIOS (filled in) */
	/* 10 */ 0x50, 0x51,		/*     push ax; push cx    */
	/* 12 */ 0xb0, 0xb6, 0xe6, 0x43,/*     mov al,0B6h; out 43h,al */
	/* 16 */ 0xb8, 0x33, 0x05,	/*     mov ax,533h         */
	/* 19 */ 0xe6, 0x42,		/*     out 42h,al          */
	/* 21 */ 0x88, 0xe0, 0xe6, 0x42,/*     mov al,ah; out 42h,al */
	/* 25 */ 0xe4, 0x61, 0x0c, 0x03, 0xe6, 0x61,			/* in al,61h; or al,3; out 61h,al */
	/* 31 */ 0xb9, 0xd4, 0x30,	/*     mov cx,12500        */
	/* 34 */ 0xe4, 0x61,		/* w:  in al,61h           */
	/* 36 */ 0x24, 0x10,		/*     and al,10h          the refresh bit, turns over every 16 us */
	/* 38 */ 0x38, 0xe0,		/*     cmp al,ah           */
	/* 40 */ 0x74, 0xf8,		/*     je w                */
	/* 42 */ 0x88, 0xc4,		/*     mov ah,al           */
	/* 44 */ 0xe2, 0xf4,		/*     loop w              */
	/* 46 */ 0xe4, 0x61, 0x24, 0xfc, 0xe6, 0x61,			/* in al,61h; and al,0FCh; out 61h,al */
	/* 52 */ 0x59, 0x58, 0xcf	/*     pop cx; pop ax; iret */
};
#endif

#if PC_APM
/* APM's protected-mode entry (INT 15h AX=5302h, 5303h), called far. The same bytes in 16- and 32-bit code segments. apm_bios.h says what the flags mean */
static const u8 r_apm[] = {
	/* 0 */ 0xe6, 0xb2,		/* L:  out PC_APM_PORT,al  */
	/* 2 */ 0x74, 0x06,		/*     jz done (10)        */
	/* 4 */ 0x72, 0xfa,		/*     jc L                */
	/* 6 */ 0xfb, 0xf4,		/*     sti; hlt            */
	/* 8 */ 0xeb, 0xf6,		/*     jmp L               */
	/* 10 */ 0xcb			/* done: retf              */
};
#endif

static const struct { u16 off; u8 len; const u8 *b; } rom[] = {
#define R(slot, a) { OFF(slot), sizeof a, a }
	R(SL_10, r10), R(SL_13, r13), R(SL_14, r14), R(SL_15, r15), R(SL_16, r16), R(SL_17, r17), R(SL_1A, r1a), R(SL_40, r40),
	R(SL_IRET, r_iret), R(SL_11, r11), R(SL_12, r12), R(SL_75, r75), R(SL_COMMON, r_common), R(SL_08, r08), R(SL_18, r18), R(SL_09, r09),
	R(SL_74, r74), R(SL_IRQ7, r_irq7), R(SL_70, r70), R(SL_EOI1, r_eoi1), R(SL_EOI2, r_eoi2), R(SL_19, r19), R(SL_POST, r_post),
	{ OFF(SL_DATA), sizeof t_config, t_config }, { OFF(SL_DATA) + 0x10, sizeof t_floppy, t_floppy },
	{ OFF(SL_DATA) + 0x60, sizeof msg18, msg18 }, { 0xfff0, sizeof r_reset, r_reset },
#if PC_SOUND
	R(SL_BEL, r_bel),
#endif
#if PC_APM
	R(SL_APM, r_apm),
#endif
};
static const u8 vectors[][2] = {		/* interrupt, slot */
	{ 0x08, SL_08 }, { 0x09, SL_09 }, { 0x0a, SL_EOI1 }, { 0x0b, SL_EOI1 }, { 0x0c, SL_EOI1 }, { 0x0d, SL_EOI1 },
	{ 0x0e, SL_EOI1 }, { 0x0f, SL_IRQ7 }, { 0x10, SL_10 }, { 0x11, SL_11 }, { 0x12, SL_12 }, { 0x13, SL_13 },
	{ 0x14, SL_14 }, { 0x15, SL_15 }, { 0x16, SL_16 }, { 0x17, SL_17 }, { 0x18, SL_18 }, { 0x19, SL_19 },
	{ 0x1a, SL_1A }, { 0x40, SL_40 }, { 0x70, SL_70 }, { 0x71, SL_EOI2 }, { 0x72, SL_EOI2 }, { 0x73, SL_EOI2 },
	{ 0x74, SL_74 }, { 0x75, SL_EOI2 }, { 0x76, SL_EOI2 }, { 0x77, SL_EOI2 },
};

/* ---- state ---- */
static CPUI386_State S;			/* the registers at the call (a snapshot; changes go through set_*) */
static struct {
	u32 touch; u8 touch_w;		/* the linear address that was missing */
	u8 waiting; u64 wait_end;	/* INT 15h/86h */
	u16 heads[4], spt[4];
	u32 cyls[4];
	u8 fchanged, floppies, hds;
	u8 pk[4], pkn;			/* mouse packet being gathered */
	u8 bounce[512];
	u16 at_cyl[2]; u8 seeking; u64 seek_end;	/* hard disks: the cylinder of the last seek; INT 13h/0Ch */
} B;
static u8 *bda;				/* host address of linear 400h */
static u8 *cfl;				/* low byte of the caller's flags in the INT frame */

uint32_t kbc_state_bytes(void);
uint32_t pc_state_bytes(void) { return sizeof M + sizeof B + sizeof S + kbc_state_bytes() + PC_LOG_ENTRIES * sizeof(pc_log_entry); }

static inline u16 r16le(const u8 *p) { return p[0] | p[1] << 8; }
static inline u32 r32le(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static inline void w16le(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static inline void w32le(u8 *p, u32 v) { w16le(p, v); w16le(p + 2, v >> 16); }

/* ---- guest memory by linear address ---- */
/* physical address of a linear one, or ~0 when the page must be brought in first (then B.touch says which) */
static u32 walk(u32 la, int write)
{
	if (!(S.cr0 >> 31)) return la;
	u32 msize = M.cfg.mem_size, pa = (S.cr3 & ~0xfffu) + (la >> 22) * 4;
	int user = (S.flags & F_VM) || (S.seg[CS] & 3) == 3;
	if (pa + 4 <= msize) {
		u8 *pd = M.cfg.mem + pa;
		u32 e = r32le(pd);
		if ((e & 1) && (!user || (e & 4)) && (!user || !write || (e & 2))) {
			pa = (e & ~0xfffu) + (la >> 12 & 0x3ff) * 4;
			if (pa + 4 <= msize) {
				u8 *pt = M.cfg.mem + pa;
				u32 t = r32le(pt);
				if ((t & 1) && (!user || (t & 4)) && (!user || !write || (t & 2))) {
					pd[0] |= 0x20;
					pt[0] |= write ? 0x60 : 0x20;
					return (t & ~0xfffu) | (la & 0xfff);
				}
			}
		}
	}
	B.touch = la; B.touch_w = write;
	return ~0u;
}
static u8 *lin(u32 la, int write)
{
	u32 pa = walk(la, write);
	if (pa == ~0u) return NULL;
	/* no memory there: reads and writes go nowhere. (No caller goes further than FFh from the pointer, the boot sector
	 * apart, which has 512 bytes from a multiple of 256.) */
	if (pa >= M.cfg.mem_size) return B.bounce + (pa & 0xff);
	return M.cfg.mem + pa;
}
static u32 seg_lin(int seg, u32 off) { return (S.seg[seg] << 4) + (off & 0xffff); }
#define LIN(v, la, w) do { if (!((v) = lin(la, w))) return TOUCH; } while (0)
#define NEED_BDA() LIN(bda, 0x400, 1)
/* a structure given by the caller, may cross a page */
static int gread(u32 la, u8 *to, int n) { while (n--) { u8 *p = lin(la++, 0); if (!p) return 0; *to++ = *p; } return 1; }
static int gcheck(u32 la, u32 n, int write)
{
	if (!(S.cr0 >> 31) || !n) return 1;
	for (u32 a = la & ~0xfffu; a <= la + n - 1; a += 4096) if (walk(a < la ? la : a, write) == ~0u) return 0;
	return 1;
}
static int gwrite(u32 la, const u8 *from, int n)
{
	if (!gcheck(la, n, 1)) return 0;
	while (n--) *lin(la++, 1) = *from++;
	return 1;
}

/* ---- registers and flags ---- */
#define REG16(r) ((u16)S.gpr[r])
#define AL_ ((u8)S.gpr[AX])
#define AH_ ((u8)(S.gpr[AX] >> 8))
static void set32(int r, u32 v) { S.gpr[r] = v; cpui386_set_gpr(M.cpu, r, v); }
static void set16(int r, u16 v) { set32(r, (S.gpr[r] & 0xffff0000u) | v); }
static void set_ah(u8 v) { set16(AX, v << 8 | AL_); }
static void set_al(u8 v) { set16(AX, (S.gpr[AX] & 0xff00) | v); }
static void ret_cf(int on) { *cfl = (*cfl & ~F_CF) | (on ? F_CF : 0); }
static void ret_zf(int on) { *cfl = (*cfl & ~F_ZF) | (on ? F_ZF : 0); }
static int unsupported(int no) { pc_log('b', no << 8 | AH_, REG16(AX)); set_ah(0x86); ret_cf(1); return DONE; }

/* ---- INT 13h ---- */
#define SEEK_US 400			/* measured on the notebook's SD card: one command */
static void geometry(int u)
{
	u32 n = M.cfg.disk_sectors[u];
	B.heads[u] = B.spt[u] = 0; B.cyls[u] = 0;
	if (!n) return;
	if (u < PC_HD0) {
		static const u16 f[][4] = { { 320, 1, 8, 40 }, { 360, 1, 9, 40 }, { 640, 2, 8, 40 }, { 720, 2, 9, 40 },
			{ 1440, 2, 9, 80 }, { 2400, 2, 15, 80 }, { 2880, 2, 18, 80 }, { 3360, 2, 21, 80 }, { 5760, 2, 36, 80 } };
		int i = 0;
		while (i < 8 && f[i][0] < n) i++;
		B.heads[u] = f[i][1]; B.spt[u] = f[i][2]; B.cyls[u] = f[i][3];
		return;
	}
	/* what the partition table was made with, if there is one; else the usual */
	u32 h = 16, s = 63;
	while (n / (h * s) > 1024 && h < 255) h = h * 2 > 255 ? 255 : h * 2;
	if (!M.cfg.disk_io(u, 0, 1, B.bounce, 0) && B.bounce[510] == 0x55 && B.bounce[511] == 0xaa)
		for (int i = 0; i < 4; i++) {
			const u8 *e = B.bounce + 446 + 16 * i;
			u32 eh = e[5] + 1, es = e[6] & 63, st = r32le(e + 8), len = r32le(e + 12);
			if (!e[4] || !es || !len || (e[0] & 0x7f)) continue;
			/* only when the end it gives in both ways is the same, or beyond what cylinder numbers reach */
			u32 last = st + len - 1, c = e[7] | (e[6] & 0xc0) << 2;
			if ((c * eh + e[5]) * es + es - 1 == last || (c >= 1022 && last / (eh * es) >= 1022)) { h = eh; s = es; break; }
		}
	B.heads[u] = h; B.spt[u] = s;
	B.cyls[u] = n / (h * s);
	if (B.cyls[u] > 1024) B.cyls[u] = 1024;
	if (!B.cyls[u]) B.cyls[u] = 1;
}
void pc_disk_changed(int u, uint32_t sectors)
{
	M.cfg.disk_sectors[u] = sectors;
	geometry(u);
	if (u < PC_HD0) B.fchanged |= 1 << u;
}
static int unit_of(u8 dl)			/* drive number to our unit, -1 = none */
{
	if (dl < 2) return dl < B.floppies ? dl : -1;
	if (dl >= 0x80 && dl < 0x80 + B.hds) return dl - 0x80 + PC_HD0;
	return -1;
}
static int disk_ret(int u, u8 err)
{
	bda[u >= PC_HD0 ? 0x74 : 0x41] = err;
	set_ah(err);
	ret_cf(err != 0);
	return DONE;
}
/* n sectors between disk and linear memory. The pages were checked before. Straight into guest memory as far as it is
 * in one piece there; a sector that is not, or that is screen memory, goes through a buffer. */
static u8 xfer(int u, u32 lba, u32 n, u32 la, int write)
{
	if (write) { M.n.disk_writes++; M.n.sectors_written += n; } else { M.n.disk_reads++; M.n.sectors_read += n; }
	const video_if *v = &M.cfg.video;
	while (n) {
		u32 pa = walk(la, !write), run;
		if (S.cr0 >> 31) {
			run = 4096 - (la & 4095);
			while (run < n * 512 && walk(la + run, !write) == pa + run) run += 4096;
		} else run = n * 512;
		u32 k = run / 512;
		if (k > n) k = n;
		if (k && (pa + k * 512 <= 0xa0000 || pa >= 0xc0000) && pa + k * 512 <= M.cfg.mem_size) {
			if (M.cfg.disk_io(u, lba, k, M.cfg.mem + pa, write)) return 0x20;
		} else {
			k = 1;
			if (!write && M.cfg.disk_io(u, lba, 1, B.bounce, 0)) return 0x20;
			for (int i = 0; i < 512; i++) {
				u32 a = walk(la + i, !write);
				if (a >= 0xa0000 && a < 0xc0000) {
					if (write) B.bounce[i] = v->mem_read8(v->ctx, a); else v->mem_write8(v->ctx, a, B.bounce[i]);
				} else if (a < M.cfg.mem_size) {
					if (write) B.bounce[i] = M.cfg.mem[a]; else M.cfg.mem[a] = B.bounce[i];
				}
			}
			if (write && M.cfg.disk_io(u, lba, 1, B.bounce, 1)) return 0x20;
		}
		lba += k; n -= k; la += k * 512;
	}
	return 0;
}
static int int13_ext(int u)
{
	u8 ah = AH_, dap[16];
	u32 si = seg_lin(DS, REG16(SI));
	switch (ah) {
	case 0x41:
		if (REG16(BX) != 0x55aa) break;
		set16(BX, 0xaa55); set16(CX, 1);
		bda[0x74] = 0; set_ah(0x21); ret_cf(0);
		return DONE;
	case 0x42: case 0x43: case 0x44: case 0x47: {
		if (!gread(si, dap, 16)) return TOUCH;
		u32 n = r16le(dap + 2), lba = r32le(dap + 8), la = (u32)r16le(dap + 6) * 16 + r16le(dap + 4);
		if (dap[0] < 16 || r32le(dap + 12)) return disk_ret(u, 1);
		if (n > M.cfg.disk_sectors[u] || lba > M.cfg.disk_sectors[u] - n) return disk_ret(u, 1);
		if (ah >= 0x44) return disk_ret(u, 0);
		if (ah == 0x43 && M.cfg.disk_readonly[u]) return disk_ret(u, 3);
		if (!gcheck(la, n * 512, ah == 0x42)) return TOUCH;
		return disk_ret(u, xfer(u, lba, n, la, ah == 0x43));
	}
	case 0x48: {
		u8 r[26];
		if (!gread(si, r, 2)) return TOUCH;
		if (r16le(r) < 26) return disk_ret(u, 1);
		memset(r, 0, 26);
		w16le(r, 26); w16le(r + 2, 2);
		w32le(r + 4, B.cyls[u]); w32le(r + 8, B.heads[u]); w32le(r + 12, B.spt[u]); w32le(r + 16, M.cfg.disk_sectors[u]);
		w16le(r + 24, 512);	/* flags: the CHS values are valid */
		if (!gwrite(si, r, 26)) return TOUCH;
		return disk_ret(u, 0);
	}
	}
	pc_log('b', 0x1300 | ah, REG16(AX));
	return disk_ret(u, 1);
}
static int int13(void)
{
	u8 ah = AH_, dl = REG16(DX);
	NEED_BDA();
	int u = unit_of(dl);
	if (u < 0) {
		if (ah == 0x15) { set_ah(0); ret_cf(0); return DONE; }
		if (ah == 0 ) return disk_ret(dl >= 0x80 ? 2 : 0, dl >= 0x80 ? 1 : 0);
		if (ah == 8 && dl < 0x80) { set16(AX, 0); set16(BX, 0); set16(CX, 0); set16(DX, B.floppies); ret_cf(B.floppies == 0); return DONE; }
		return disk_ret(dl >= 0x80 ? 2 : 0, dl >= 0x80 ? 1 : 0x80);
	}
	switch (ah) {
	case 0x00: case 0x0d: return disk_ret(u, 0);
	case 0x01: { u8 e = bda[u >= PC_HD0 ? 0x74 : 0x41]; set_ah(e); ret_cf(e != 0); return DONE; }
	case 0x02: case 0x03: case 0x04: {
		u32 n = AL_, cx = REG16(CX), s = cx & 63, h = REG16(DX) >> 8, c = cx >> 8 | (cx & 0xc0) << 2;
		if (u < PC_HD0) { s = cx & 0xff; c = cx >> 8; }
		if (!M.cfg.disk_sectors[u]) { set_al(0); return disk_ret(u, 0x80); }
		if (B.fchanged >> u & 1) { B.fchanged &= ~(1 << u); set_al(0); return disk_ret(u, 6); }
		if (!n || !s) { set_al(0); return disk_ret(u, 1); }
		u32 lba = (c * B.heads[u] + h) * B.spt[u] + s - 1;
		if (s > B.spt[u] || h >= B.heads[u] || lba + n > M.cfg.disk_sectors[u]) { set_al(0); return disk_ret(u, 4); }
		if (ah == 4) return disk_ret(u, 0);
		if (ah == 3 && M.cfg.disk_readonly[u]) { set_al(0); return disk_ret(u, 3); }
		u32 la = seg_lin(ES, REG16(BX));
		if (!gcheck(la, n * 512, ah == 2)) return TOUCH;
		u8 e = xfer(u, lba, n, la, ah == 3);
		if (e) set_al(0);
		return disk_ret(u, e);
	}
	case 0x05:					/* format a track */
		if (u < PC_HD0) {
			u32 cx = REG16(CX), h = REG16(DX) >> 8, c = cx >> 8;
			if (!M.cfg.disk_sectors[u]) return disk_ret(u, 0x80);
			if (M.cfg.disk_readonly[u]) return disk_ret(u, 3);
			u32 lba = (c * B.heads[u] + h) * B.spt[u];
			if (h >= B.heads[u] || lba + B.spt[u] > M.cfg.disk_sectors[u]) return disk_ret(u, 4);
			memset(B.bounce, 0xf6, 512);
			for (int i = 0; i < B.spt[u]; i++) if (M.cfg.disk_io(u, lba + i, 1, B.bounce, 1)) return disk_ret(u, 0x20);
		}
		return disk_ret(u, 0);
	case 0x08:
		if (u < PC_HD0) {
			set16(AX, 0);
			set16(BX, M.cfg.disk_sectors[u] >= 5760 ? 6 : 4);
			set16(CX, (B.cyls[u] ? B.cyls[u] - 1 : 79) << 8 | (B.spt[u] ? B.spt[u] : 18));
			set16(DX, 1 << 8 | B.floppies);
			cpui386_load_seg(M.cpu, ES, 0xf000);
			set16(DI, OFF(SL_DATA) + 0x10);
		} else {
			u32 c = B.cyls[u] - 1;
			set16(AX, 0);
			set16(CX, (c & 0xff) << 8 | (c >> 2 & 0xc0) | B.spt[u]);
			set16(DX, (B.heads[u] - 1) << 8 | B.hds);
		}
		bda[u >= PC_HD0 ? 0x74 : 0x41] = 0;
		ret_cf(0);
		return DONE;
	case 0x0c: case 0x11: {		/* seek, recalibrate. Only programs that measure a disk ask for them, and divide by the time they take (Norton SI): to another
					 * cylinder it is what a command of the card takes. Reads and writes do not wait for it. */
		if (u < PC_HD0) break;
		u32 cx = REG16(CX), c = ah == 0x0c ? cx >> 8 | (cx & 0xc0) << 2 : 0;
		if (c >= B.cyls[u]) return disk_ret(u, 4);
		if (!B.seeking) {
			if (c == B.at_cyl[u - PC_HD0]) return disk_ret(u, 0);
			B.at_cyl[u - PC_HD0] = c; B.seeking = 1; B.seek_end = now_us() + SEEK_US;
		}
		if ((s64)(B.seek_end - now_us()) > 0) {	/* ask again at once, with interrupts on as in a real BIOS (a tick that waits until the caller's STI spoils its measurement) */
			cpu_setflags(M.cpu, F_IF, 0);
			B.touch = 0x400; B.touch_w = 0;
			return TOUCH;
		}
		B.seeking = 0;
		return disk_ret(u, 0);
	}
	case 0x09: case 0x10: case 0x14:	/* set up, ready, self test */
		if (u >= PC_HD0) return disk_ret(u, 0);
		break;
	case 0x15:
		if (u >= PC_HD0) {
			u32 n = (u32)B.cyls[u] * B.heads[u] * B.spt[u];
			set16(CX, n >> 16); set16(DX, n);
			set_ah(3);
		} else set_ah(2);			/* a floppy with a change line */
		ret_cf(0);
		return DONE;
	case 0x16:
		if (u >= PC_HD0) break;
		if (B.fchanged >> u & 1) { B.fchanged &= ~(1 << u); return disk_ret(u, 6); }
		return disk_ret(u, 0);
	case 0x17: case 0x18:
		if (u >= PC_HD0) break;
		if (ah == 0x18) { cpui386_load_seg(M.cpu, ES, 0xf000); set16(DI, OFF(SL_DATA) + 0x10); }
		return disk_ret(u, 0);
	default:
		if (ah >= 0x41 && ah <= 0x48 && u >= PC_HD0) return int13_ext(u);
	}
	pc_log('b', 0x1300 | ah, REG16(AX));
	return disk_ret(u, 1);
}

/* ---- INT 19h ---- */
static int int19(void)
{
	static const u8 order[2][2] = { { PC_FD0, PC_HD0 }, { PC_HD0, PC_FD0 } };
	u8 *b;
	NEED_BDA();
	LIN(b, 0x7c00, 1);
#if PC_SOUND
	u8 *v = M.cfg.mem + 4 * 0x10;
	if (r16le(v + 2) != 0xf000) { memcpy(M.cfg.mem + 0xf0000 + OFF(SL_BEL) + 6, v, 4); w32le(v, 0xf0000000u | OFF(SL_BEL)); }
#endif
	for (int i = 0; i < 2; i++) {
		int u = order[M.cfg.boot_hd_first != 0][i];
		B.fchanged = 0;
		if (!M.cfg.disk_sectors[u] || M.cfg.disk_io(u, 0, 1, b, 0)) continue;
		if (u >= PC_HD0 ? r16le(b + 510) != 0xaa55 : (b[0] != 0xeb && b[0] != 0xe9 && b[0] != 0xfa && b[0] != 0x33)) continue;
		for (int r = 0; r < 8; r++) set32(r, 0);
		set32(SP, 0x7c00);
		set32(DX, u >= PC_HD0 ? 0x80 : 0);
		for (int s = 0; s < 6; s++) if (s != CS) cpui386_load_seg(M.cpu, s, 0);
		return DONE;
	}
	return DONE_C;
}

/* ---- keyboard: INT 9 and INT 16h over the buffer in the BIOS data area ---- */
static const char kplain[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";
static const char kshift[] = "\0\033!@#$%^&*()_+\b\0QWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
static const u8 kpad[] = "789-456+1230.";
static const u8 kpad_ctrl[] = { 0x77, 0x8d, 0x84, 0x8e, 0x73, 0x8f, 0x74, 0x90, 0x75, 0x91, 0x76, 0x92, 0x93 };

static int key_put(u16 k)
{
	u16 t = r16le(bda + 0x1c), n = t + 2;
	if (n >= r16le(bda + 0x82)) n = r16le(bda + 0x80);
	if (n == r16le(bda + 0x1a) || t < 0x1e || t > 0xfe) return 0;
	w16le(bda + t, k);
	w16le(bda + 0x1c, n);
	return 1;
}
/* 0 nothing left, 1 Ctrl-Break, 2 Print Screen, 3 Pause, 4 restart */
static int key_in(u8 sc)
{
	u8 *f0 = bda + 0x17, *f1 = bda + 0x18, *f3 = bda + 0x96, code = sc & 0x7f;
	int up = sc >> 7, e0 = *f3 & 2, e1 = *f3 & 1, act = 0, bit = 0;
	if (sc == 0xe0) { *f3 |= 2; return 0; }
	if (sc == 0xe1) { *f3 |= 1; return 0; }
	if (sc == 0xfa || sc == 0xfe || sc == 0xee) return 0;		/* the keyboard's answers */
	*f3 &= ~2;
	if (e1) {						/* E1 1D 45: Pause */
		if (code == 0x1d) return 0;
		*f3 &= ~1;
		if (code == 0x45 && !up && !(*f1 & 8)) { *f1 |= 8; return 3; }
		return 0;
	}
	switch (code) {
	case 0x2a: if (e0) return 0; bit = 2; break;
	case 0x36: if (e0) return 0; bit = 1; break;
	case 0x1d:
		if (e0) { if (up) *f3 &= ~4; else *f3 |= 4; } else { if (up) *f1 &= ~1; else *f1 |= 1; }
		if ((*f1 & 1) || (*f3 & 4)) *f0 |= 4; else *f0 &= ~4;
		return 0;
	case 0x38:
		if (e0) { if (up) *f3 &= ~8; else *f3 |= 8; } else { if (up) *f1 &= ~2; else *f1 |= 2; }
		if ((*f1 & 2) || (*f3 & 8)) *f0 |= 8; else *f0 &= ~8;
		if (up && bda[0x19]) { key_put(bda[0x19]); bda[0x19] = 0; }
		return 0;
	case 0x3a: bit = 0x40; break;
	case 0x45: if (*f0 & 4) { if (!up) { *f1 |= 8; act = 3; } return act; } bit = 0x20; break;
	case 0x46:
		if (*f0 & 4) {
			if (up) return 0;
			bda[0x71] |= 0x80;
			w16le(bda + 0x1a, r16le(bda + 0x80)); w16le(bda + 0x1c, r16le(bda + 0x80));
			key_put(0);
			return 1;
		}
		bit = 0x10; break;
	}
	if (bit) {
		if (bit < 4) { if (up) *f0 &= ~bit; else *f0 |= bit; return 0; }
		if (up) *f1 &= ~bit;
		else if (!(*f1 & bit)) { *f1 |= bit; *f0 ^= bit; bda[0x97] = (bda[0x97] & ~7) | (*f0 >> 4 & 7); kbc_leds(*f0 >> 4 & 7); }
		return 0;
	}
	if (code == 0x52) { if (up) *f1 &= ~0x80; else if (!(*f1 & 0x80)) { *f1 |= 0x80; if (!(*f0 & 0x0f)) *f0 ^= 0x80; } }
	if (up) return 0;
	if (*f1 & 8) { *f1 &= ~8; return 0; }			/* any key ends Pause */

	int shift = (*f0 & 3) != 0, ctrl = *f0 & 4, alt = *f0 & 8;
	u16 k = 0xffff;
	if (code == 0x53 && ctrl && alt) { w16le(bda + 0x72, 0x1234); M.reset_req = 1; return 4; }
	if (code == 0x37 && e0) return ctrl ? (key_put(0x7200), 0) : 2;
	if (code < sizeof kplain - 1 && kplain[code]) {
		u8 c = kplain[code], C = kshift[code];
		if (e0 && code != 0x1c && code != 0x35) return 0;
		int letter = c >= 'a' && c <= 'z';
		if (letter && (*f0 & 0x40)) shift = !shift;
		if (alt) {
			if (code == 0x1c) k = e0 ? 0xa600 : 0x1c00;
			else if (code == 0x35) k = e0 ? 0xa400 : 0x3500;
			else if (code == 0x01) k = 0x0100;
			else if (code >= 2 && code <= 0x0d) k = (code + 0x76) << 8;
			else if (code == 0x0f) k = 0xa500;
			else k = code << 8;
		} else if (ctrl) {
			if (letter) k = code << 8 | (c & 0x1f);
			else switch (code) {
			case 0x01: k = 0x011b; break;
			case 0x03: k = 0x0300; break;
			case 0x07: k = 0x071e; break;
			case 0x0c: k = 0x0c1f; break;
			case 0x0e: k = 0x0e7f; break;
			case 0x0f: k = 0x9400; break;
			case 0x1a: k = 0x1a1b; break;
			case 0x1b: k = 0x1b1d; break;
			case 0x1c: k = e0 ? 0xe00a : 0x1c0a; break;
			case 0x2b: k = 0x2b1c; break;
			case 0x35: if (e0) k = 0x9500; break;
			}
		} else if (e0) k = 0xe000 | c;
		else if (code == 0x0f && shift) k = 0x0f00;
		else k = code << 8 | (shift ? C : c);
	} else if (code == 0x39) k = 0x3920;
	else if (code == 0x37) k = alt ? 0x3700 : ctrl ? 0x9600 : 0x372a;
	else if (code >= 0x3b && code <= 0x44) k = (code + (alt ? 0x2d : ctrl ? 0x23 : shift ? 0x19 : 0)) << 8;
	else if (code == 0x57 || code == 0x58) k = (code - 0x57 + (alt ? 0x8b : ctrl ? 0x89 : shift ? 0x87 : 0x85)) << 8;
	else if (code == 0x56) k = shift ? 0x567c : 0x565c;
	else if (code >= 0x47 && code <= 0x53) {
		int i = code - 0x47;
		if (e0) k = alt ? (code + 0x50) << 8 : (ctrl ? kpad_ctrl[i] : code) << 8 | 0xe0;
		else if (code == 0x4a || code == 0x4e) k = ctrl ? kpad_ctrl[i] << 8 : alt ? code << 8 : code << 8 | kpad[i];
		else if (alt) { if (code != 0x53) bda[0x19] = bda[0x19] * 10 + kpad[i] - '0'; return 0; }
		else if (ctrl) k = kpad_ctrl[i] << 8;
		else if (shift != ((*f0 & 0x20) != 0)) k = code << 8 | kpad[i];
		else k = code == 0x4c ? 0x4c00 : code << 8;
	}
	if (k != 0xffff) key_put(k);
	else if (code > 0x58) pc_log('b', 0x0900 | code, sc);
	return act;
}
static int int09(void)
{
	NEED_BDA();
	set_al(key_in(AL_));
	return DONE;
}
/* the key at the head as function 0/1 (old) or 10h/11h gives it; 0 = the old functions skip it */
static int key_old(u16 *k)
{
	u8 lo = *k, hi = *k >> 8;
	if (hi == 0xe0) { *k = (lo == '/' ? 0x35 : 0x1c) << 8 | lo; return 1; }
	if (lo == 0xe0 && hi) { *k = hi << 8; return 1; }
	return !(hi > 0x84 && lo == 0) || hi == 0;
}
#if PC_APM
#include "apm_bios.h"		/* INT 15h/53h; and int16() tells it when a program only waits for a key */
#endif
static int int16(void)
{
	u8 ah = AH_;
	NEED_BDA();
	switch (ah) {
	case 0x00: case 0x10: case 0x01: case 0x11: case 0x20: case 0x21:
		for (;;) {
			u16 h = r16le(bda + 0x1a);
			if (h == r16le(bda + 0x1c)) {
				if (!(ah & 1)) return WAIT;
				ret_zf(1);
#if PC_APM
				apm_poll();
#endif
				return DONE;
			}
			u16 k = r16le(bda + (h & 0xff)), n = h + 2;
			int good = ah >= 0x10 || key_old(&k);
			if (n >= r16le(bda + 0x82)) n = r16le(bda + 0x80);
			if (!good || !(ah & 1)) w16le(bda + 0x1a, n);
			if (!good) continue;
			set16(AX, k);
			if (ah & 1) ret_zf(0);
			return DONE;
		}
	case 0x02: set_al(bda[0x17]); return DONE;
	case 0x12: case 0x22:
		set16(AX, ((bda[0x18] & 0x73) | (bda[0x18] & 4) << 5 | (bda[0x96] & 0x0c)) << 8 | bda[0x17]);
		return DONE;
	case 0x03: return DONE;				/* repeat rate: the keyboard keeps its own */
	case 0x05: set_al(!key_put(REG16(CX))); return DONE;
	case 0x09: set_al(0x20); return DONE;		/* functions 10h-12h are there */
	case 0x92: set_ah(0x80); return DONE;		/* the probe of KEYB: 10h-12h are there */
	case 0xa2: return DONE;
	}
	pc_log('b', 0x1600 | ah, REG16(AX));
	return DONE;
}

/* ---- INT 1Ah ---- */
static u8 bcd(int v) { return v / 10 << 4 | v % 10; }
static int unbcd(u8 v) { return (v >> 4) * 10 + (v & 15); }
static int int1a(void)
{
	int y, mo, d, h, mi, s, wd;
	NEED_BDA();
	switch (AH_) {
	case 0: {
		u32 t = r32le(bda + 0x6c);
		set16(CX, t >> 16); set16(DX, t); set_al(bda[0x70]);
		bda[0x70] = 0;
		ret_cf(0);
		return DONE;
	}
	case 1: w16le(bda + 0x6e, REG16(CX)); w16le(bda + 0x6c, REG16(DX)); bda[0x70] = 0; set_ah(0); ret_cf(0); return DONE;
	case 2: case 4:
		secs_to_date(rtc_seconds(), &y, &mo, &d, &h, &mi, &s, &wd);
		if (AH_ == 2) { set16(CX, bcd(h) << 8 | bcd(mi)); set16(DX, bcd(s) << 8 | (M.cmos[0x0b] & 1)); }
		else { set16(CX, bcd(y / 100) << 8 | bcd(y % 100)); set16(DX, bcd(mo) << 8 | bcd(d)); }
		set_ah(0); ret_cf(0);
		return DONE;
	case 3: case 5:
		secs_to_date(rtc_seconds(), &y, &mo, &d, &h, &mi, &s, &wd);
		if (AH_ == 3) { h = unbcd(REG16(CX) >> 8); mi = unbcd(REG16(CX)); s = unbcd(REG16(DX) >> 8); }
		else { y = unbcd(REG16(CX) >> 8) * 100 + unbcd(REG16(CX)); mo = unbcd(REG16(DX) >> 8); d = unbcd(REG16(DX)); }
		rtc_set_seconds(date_to_secs(y, mo, d, h, mi, s));
		set_ah(0); ret_cf(0);
		return DONE;
	case 6:						/* alarm: one at a time */
		if (M.cmos[0x0b] & 0x20) { ret_cf(1); return DONE; }
		M.cmos[5] = REG16(CX) >> 8; M.cmos[3] = REG16(CX); M.cmos[1] = REG16(DX) >> 8;
		M.cmos[0x0b] |= 0x20;
		M.rtc_next = now_us();
		pic_unmask(2); pic_unmask(8);
		set_ah(0); ret_cf(0);
		return DONE;
	case 7: M.cmos[0x0b] &= ~0x20; set_ah(0); ret_cf(0); return DONE;
	}
	pc_log('b', 0x1a00 | AH_, REG16(AX));		/* PCI (B1h) and the rest */
	ret_cf(1);
	return DONE;
}

/* ---- INT 15h ---- */
static int mouse_fn(void)			/* C2h, pointing device */
{
	static const u8 rates[7] = { 10, 20, 40, 60, 80, 100, 200 };
	u8 bh = REG16(BX) >> 8, *e, err = 0;
	LIN(e, r16le(bda + 0x0e) * 16, 1);
	switch (AL_) {
	case 0:
		if (bh > 1) { err = 2; break; }
		if (bh && !(e[0x27] & 0x80)) { err = 5; break; }	/* no handler */
		B.pkn = 0;
		mouse_bios(bh);
		break;
	case 1: mouse_reset(); mouse_bios(0); B.pkn = 0; set16(BX, 0x00aa); break;
	case 2: if (bh > 6) err = 2; else mouse_set(0, rates[bh]); break;
	case 3: if (bh > 3) err = 2; else mouse_set(1, bh); break;
	case 4: set16(BX, bh & 0); break;
	case 5: if (bh < 1 || bh > 8) { err = 2; break; } mouse_reset(); mouse_bios(0); e[0x26] = bh - 1; B.pkn = 0; break;
	case 6:
		if (bh == 0) { set16(BX, mouse_status(0)); set16(CX, mouse_status(1)); set16(DX, mouse_status(2)); }
		else if (bh < 3) mouse_set(2, bh - 1);
		else err = 1;
		break;
	case 7:
		w16le(e + EBDA_MOUSE, REG16(BX)); w16le(e + EBDA_MOUSE + 2, S.seg[ES]);
		if (REG16(BX) || S.seg[ES]) e[0x27] |= 0x80; else { e[0x27] &= ~0x80; mouse_bios(0); }
		break;
	default: pc_log('b', 0xc200 | AL_, REG16(BX)); err = 1;
	}
	set_ah(err);
	ret_cf(err != 0);
	return DONE;
}
static int int74(void)				/* a byte from the mouse, in AL */
{
	u8 *e;
	NEED_BDA();
	LIN(e, r16le(bda + 0x0e) * 16, 1);
	u8 v = AL_;
	if (B.pkn == 0 && !(v & 8)) return DONE;		/* out of step: wait for a first byte */
	B.pk[B.pkn++] = v;
	if (B.pkn < 3) return DONE;
	B.pkn = 0;
	if (!(e[0x27] & 0x80)) return DONE;
	set16(AX, B.pk[0]); set16(BX, B.pk[1]); set16(CX, B.pk[2]); set16(DX, 0);
	cpui386_load_seg(M.cpu, DS, r16le(bda + 0x0e));
	return DONE_C;
}
static int block_move(void)
{
	u8 g[32];
	u32 n = (u32)REG16(CX) * 2;
	if (!gread(seg_lin(ES, REG16(SI)), g, 32)) return TOUCH;
	u32 s = r16le(g + 18) | g[20] << 16 | (u32)g[23] << 24, d = r16le(g + 26) | g[28] << 16 | (u32)g[31] << 24;
	const video_if *v = &M.cfg.video;
	if (n > 0x10000) { set_ah(2); ret_cf(1); return DONE; }
	if (s + n <= M.cfg.mem_size && d + n <= M.cfg.mem_size && (s + n <= 0xa0000 || s >= 0xc0000) && (d + n <= 0xa0000 || d >= 0xc0000))
		memmove(M.cfg.mem + d, M.cfg.mem + s, n);
	else for (u32 i = 0; i < n; i++) {
		u32 a = s + i, b = d + i;
		u8 c = a >= 0xa0000 && a < 0xc0000 ? v->mem_read8(v->ctx, a) : a < M.cfg.mem_size ? M.cfg.mem[a] : 0xff;
		if (b >= 0xa0000 && b < 0xc0000) v->mem_write8(v->ctx, b, c); else if (b < M.cfg.mem_size) M.cfg.mem[b] = c;
	}
	set_ah(0); ret_cf(0); ret_zf(1);
	return DONE;
}
static int int15(void)
{
	u8 ah = AH_;
	u32 ext = M.cfg.mem_size > 0x100000 ? (M.cfg.mem_size - 0x100000) >> 10 : 0;
	if (ah == 0x4f) { ret_cf(1); return DONE; }	/* keyboard intercept: the key is wanted */
#if PC_APM
	if (ah == 0x53) return int15_apm();
#endif
	NEED_BDA();
	switch (ah) {
	case 0x24:
		switch (AL_) {
		case 0: M.port92 &= ~2; set_ah(0); break;
		case 1: M.port92 |= 2; set_ah(0); break;
		case 2: set16(AX, M.port92 >> 1 & 1); break;
		case 3: set16(BX, 3); set_ah(0); break;
		default: return unsupported(0x15);
		}
		ret_cf(0);
		return DONE;
	case 0x80: case 0x81: case 0x82: case 0x85: case 0x90: case 0x91: set_ah(0); ret_cf(0); return DONE;
	case 0x86: {
		if (!B.waiting) { B.waiting = 1; B.wait_end = now_us() + ((u32)REG16(CX) << 16 | REG16(DX)); }
		s64 left = (s64)(B.wait_end - now_us());
		if (left > 60000) return WAIT;
		if (left > 0) { cpu_setflags(M.cpu, F_IF, 0); B.touch = 0x400; B.touch_w = 0; return TOUCH; }	/* ask again at once, interrupts on: up to 60 ms */
		B.waiting = 0;
		ret_cf(0);
		return DONE;
	}
	case 0x87: return block_move();
	case 0x88: set16(AX, ext > 0xfc00 ? 0xfc00 : ext); ret_cf(0); return DONE;
	case 0xc0: cpui386_load_seg(M.cpu, ES, 0xf000); set16(BX, OFF(SL_DATA)); set_ah(0); ret_cf(0); return DONE;
	case 0xc1: cpui386_load_seg(M.cpu, ES, r16le(bda + 0x0e)); ret_cf(0); return DONE;
	case 0xc2: return mouse_fn();
	case 0xe8:
		if (AL_ == 1) {
			u32 lo = ext > 0x3c00 ? 0x3c00 : ext, hi = ext > 0x3c00 ? (ext - 0x3c00) >> 6 : 0;
			set16(AX, lo); set16(CX, lo); set16(BX, hi); set16(DX, hi);
			ret_cf(0);
			return DONE;
		}
		if (AL_ == 0x20 && S.gpr[DX] == 0x534d4150) {
			u32 i = S.gpr[BX], r[5] = { 0, 0, 0, 0, 1 };
			static const u32 map[3][3] = { { 0, 0x9fc00, 1 }, { 0x9fc00, 0x400, 2 }, { 0xf0000, 0x10000, 2 } };
			if (i > 3 || S.gpr[CX] < 20) { ret_cf(1); set_ah(0x86); return DONE; }
			if (i < 3) { r[0] = map[i][0]; r[2] = map[i][1]; r[4] = map[i][2]; }
			else { r[0] = 0x100000; r[2] = ext << 10; }
			u8 b[20];
			for (int k = 0; k < 5; k++) w32le(b + 4 * k, r[k]);
			if (!gwrite(seg_lin(ES, REG16(DI)), b, 20)) return TOUCH;
			set32(AX, 0x534d4150); set32(CX, 20); set32(BX, i == 3 ? 0 : i + 1);
			ret_cf(0);
			return DONE;
		}
	}
	return unsupported(0x15);
}

#ifdef PC_COM1
#include "bios14.h"			/* INT 14h: COM1 */
#endif

/* ---- INT 10h of our own, only without a VGA BIOS: 80 x 25 text ---- */
static const u8 mode3[] = {	/* sequencer 0-4, CRTC 0-18h, graphics 0-8, attribute 0-14h */
	3, 0, 3, 0, 2,
	0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0, 0x4f, 0x0d, 0x0e, 0, 0, 0, 0, 0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff,
	0, 0, 0, 0, 0, 0x10, 0x0e, 0, 0xff,
	0, 1, 2, 3, 4, 5, 0x14, 7, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x0c, 0, 0x0f, 8, 0
};
static void vout(int p, u8 v) { M.cfg.video.port_write(M.cfg.video.ctx, p, v); }
static void vmem(u32 a, u16 v) { M.cfg.video.mem_write16(M.cfg.video.ctx, a, v); }
static u16 vget(u32 a) { return M.cfg.video.mem_read16(M.cfg.video.ctx, a); }
static void set_cursor(void)
{
	u16 p = bda[0x51] * 80 + bda[0x50];
	vout(0x3d4, 14); vout(0x3d5, p >> 8); vout(0x3d4, 15); vout(0x3d5, p);
}
static void set_mode3(void)
{
	const u8 *t = mode3;
	vout(0x3c2, 0x67);
	for (int i = 0; i < 5; i++) { vout(0x3c4, i); vout(0x3c5, *t++); }
	vout(0x3d4, 0x11); vout(0x3d5, 0);
	for (int i = 0; i < 25; i++) { vout(0x3d4, i); vout(0x3d5, *t++); }
	for (int i = 0; i < 9; i++) { vout(0x3ce, i); vout(0x3cf, *t++); }
	M.cfg.video.port_read(M.cfg.video.ctx, 0x3da);
	for (int i = 0; i < 21; i++) { vout(0x3c0, i); vout(0x3c0, *t++); }
	vout(0x3c0, 0x20);
	vout(0x3c6, 0xff); vout(0x3c8, 0);
	for (int i = 0; i < 64; i++) for (int c = 2; c >= 0; c--) vout(0x3c9, (i >> c & 1) * 42 + (i >> (c + 3) & 1) * 21);
	if (M.cfg.font16) {
		vout(0x3c4, 2); vout(0x3c5, 4); vout(0x3c4, 4); vout(0x3c5, 6);
		vout(0x3ce, 5); vout(0x3cf, 0); vout(0x3ce, 6); vout(0x3cf, 4);
		for (int c = 0; c < 256; c++) for (int i = 0; i < 16; i++)
			M.cfg.video.mem_write8(M.cfg.video.ctx, 0xa0000 + c * 32 + i, M.cfg.font16[c * 16 + i]);
		vout(0x3c4, 2); vout(0x3c5, 3); vout(0x3c4, 4); vout(0x3c5, 2);
		vout(0x3ce, 5); vout(0x3cf, 0x10); vout(0x3ce, 6); vout(0x3cf, 0x0e);
	}
	for (int i = 0; i < 2000; i++) vmem(0xb8000 + i * 2, 0x0720);
	bda[0x49] = 3; w16le(bda + 0x4a, 80); w16le(bda + 0x4c, 4096); w16le(bda + 0x4e, 0);
	memset(bda + 0x50, 0, 16); w16le(bda + 0x60, 0x0d0e); bda[0x62] = 0; w16le(bda + 0x63, 0x3d4);
	bda[0x84] = 24; w16le(bda + 0x85, 16);
}
static void scroll(int n, u8 attr, int r0, int c0, int r1, int c1, int down)
{
	if (r1 > 24) r1 = 24;
	if (c1 > 79) c1 = 79;
	if (!n || n > r1 - r0) n = r1 - r0 + 1;
	for (int i = 0; i <= r1 - r0; i++) {
		int r = down ? r1 - i : r0 + i, q = down ? r - n : r + n;
		for (int c = c0; c <= c1; c++)
			vmem(0xb8000 + (r * 80 + c) * 2, q < r0 || q > r1 ? attr << 8 | 0x20 : vget(0xb8000 + (q * 80 + c) * 2));
	}
}
static int int10(void)
{
	NEED_BDA();
	u8 al = AL_, *cx = bda + 0x50, *cy = bda + 0x51;
	switch (AH_) {
	case 0: if ((al & 0x7f) > 3) pc_log('b', 0x1000, al); set_mode3(); set_cursor(); return DONE;
	case 1: w16le(bda + 0x60, REG16(CX)); vout(0x3d4, 10); vout(0x3d5, REG16(CX) >> 8); vout(0x3d4, 11); vout(0x3d5, REG16(CX)); return DONE;
	case 2: *cx = REG16(DX); *cy = REG16(DX) >> 8; set_cursor(); return DONE;
	case 3: set16(CX, r16le(bda + 0x60)); set16(DX, *cy << 8 | *cx); return DONE;
	case 5: return DONE;
	case 6: case 7: scroll(al, REG16(BX) >> 8, REG16(CX) >> 8, REG16(CX) & 0xff, REG16(DX) >> 8, REG16(DX) & 0xff, AH_ == 7); return DONE;
	case 8: set16(AX, vget(0xb8000 + (*cy * 80 + *cx) * 2)); return DONE;
	case 9: case 10: {
		u32 a = 0xb8000 + (*cy * 80 + *cx) * 2;
		for (int n = REG16(CX); n > 0 && a < 0xb8000 + 4000; n--, a += 2)
			vmem(a, (AH_ == 9 ? REG16(BX) & 0xff : vget(a) >> 8) << 8 | al);
		return DONE;
	}
	case 14: {
		u32 a = 0xb8000 + (*cy * 80 + *cx) * 2;
		if (al == 13) *cx = 0; else if (al == 10) ++*cy; else if (al == 8) { if (*cx) --*cx; } else if (al != 7) {
			vmem(a, (vget(a) & 0xff00) | al);
			if (++*cx == 80) { *cx = 0; ++*cy; }
		}
		if (*cy > 24) { *cy = 24; scroll(1, 7, 0, 0, 24, 79, 0); }
		set_cursor();
		return DONE;
	}
	case 15: set16(AX, 80 << 8 | bda[0x49]); set16(BX, REG16(BX) & 0xff); return DONE;
	}
	pc_log('b', 0x1000 | AH_, REG16(AX));
	return DONE;
}

/* ---- power on ---- */
void bios_install(void)
{
	u8 *r = M.cfg.mem + 0xf0000;
	/* what is no memory reads as ones: adapters are looked for there */
	memset(M.cfg.mem + 0xc0000, 0xff, 0x40000);
	if (M.cfg.vga_rom) memcpy(M.cfg.mem + 0xc0000, M.cfg.vga_rom, M.cfg.vga_rom_size);
	for (unsigned i = 0; i < sizeof rom / sizeof rom[0]; i++) memcpy(r + rom[i].off, rom[i].b, rom[i].len);
	if (M.cfg.disk_size) for (int u = PC_HD0; u < PC_DISKS; u++) M.cfg.disk_sectors[u] = M.cfg.disk_size(u, M.cfg.disk_sectors[u]);
	B.floppies = M.cfg.disk_sectors[PC_FD1] ? 2 : 1;	/* drive A: is always there, perhaps empty */
	B.hds = M.cfg.disk_sectors[PC_HD0] ? M.cfg.disk_sectors[PC_HD1] ? 2 : 1 : 0;
	for (int u = 0; u < PC_DISKS; u++) geometry(u);
	for (int i = 0; i < 2; i++) {				/* INT 41h / 46h tables */
		u8 *t = r + OFF(SL_DATA) + 0x20 + 16 * i;
		memset(t, 0, 16);
		w16le(t, B.cyls[PC_HD0 + i]); t[2] = B.heads[PC_HD0 + i]; t[8] = B.heads[PC_HD0 + i] > 8 ? 8 : 0;
		w16le(t + 5, 0xffff); w16le(t + 12, B.cyls[PC_HD0 + i]); t[14] = B.spt[PC_HD0 + i];
	}
	u8 sum = 0;
	for (int i = 0; i < 0xffff; i++) sum += r[i];
	r[0xffff] = -sum;
}
/* ---- the start-up screen, as PCs of the time had one: who we are, the memory counted up, a table of what is there. r_post asks for it a
 * character at a time and prints with INT 10h/0Eh. cfg.post_screen: 0 none, 1 at once, 2 with the count running and a second to read it
 * (a key ends the waiting; after Ctrl-Alt-Del there is none, as there the memory test was left out). The text lies in guest memory nobody uses yet. */
#define BN_AT 0x8000
static struct { u16 pos; u8 on, slow, wait, li; u32 k, total, tick; char line[28]; } BN;
static char *bn_s(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *bn_u(char *p, u32 v, int w)		/* decimal, right in w places */
{
	char d[10];
	int n = 0;
	do d[n++] = '0' + v % 10; while (v /= 10);
	for (int i = n; i < w; i++) *p++ = ' ';
	while (n) *p++ = d[--n];
	return p;
}
static char *bn_half(char *p, const char *a, const char *v)
{
	char *e = p + 37;
	p = bn_s(bn_s(bn_s(p, a), ": "), v);
	while (p < e) *p++ = ' ';
	return p;
}
static char *bn_row(char *p, const char *a, const char *av, const char *b, const char *bv)
{
	*p++ = (char)0xba; *p++ = ' ';
	p = bn_half(bn_half(p, a, av), b, bv);
	*p++ = (char)0xba;
	return bn_s(p, "\r\n");
}
static char *bn_bar(char *p, u8 l, u8 r)
{
	*p++ = l;
	for (int i = 0; i < 75; i++) *p++ = (char)0xcd;
	*p++ = r;
	return bn_s(p, "\r\n");
}
static void bn_build(void)
{
	char *p = (char *)M.cfg.mem + BN_AT, hd[2][12], ext[12];
	const char *com = "None";
	u32 x = M.cfg.mem_size > 0x100000 ? (M.cfg.mem_size - 0x100000) >> 10 : 0;
	BN.total = 640 + x;
	*bn_s(bn_u(ext, x, 0), "K") = 0;
	for (int i = 0; i < 2; i++) {
		u32 s = M.cfg.disk_sectors[PC_HD0 + i];
		*(s ? bn_s(bn_u(hd[i], (s + 1024) >> 11, 0), " MB") : bn_s(hd[i], "None")) = 0;
	}
#ifdef PC_COM1
	if (uart_there()) com = "COM1, 3F8h";
#endif
	p = bn_s(p, "VNB386 Notebook BIOS v1.00\r\nCopyright (C) 2026, Vintage Notebook, built on the RP2350B\r\n\r\n");
	p = bn_s(p, M.cfg.fpu ? "80386DX-33 CPU with 80387\r\n" : "80386DX-33 CPU\r\n");
	*p++ = 1;					/* the memory count */
	p = bn_s(p, "\r\n\r\n");
	p = bn_bar(p, 0xc9, 0xbb);
	p = bn_row(p, "CPU Type      ", "80386DX", "Base Memory    ", "640K");
	p = bn_row(p, "Co-Processor  ", M.cfg.fpu ? "80387" : "None", "Extended Memory", ext);
	p = bn_row(p, "Diskette A    ", "1.44M, 3.5 in.", "Display        ", M.cfg.vga_rom ? "VGA" : "Text only");
	p = bn_row(p, "Hard Disk C   ", hd[0], "Serial Port    ", com);
#if PC_SOUND
	p = bn_row(p, "Hard Disk D   ", hd[1], "Sound          ", "Sound Blaster, 220h");
#else
	p = bn_row(p, "Hard Disk D   ", hd[1], "Sound          ", "PC speaker");
#endif
	p = bn_bar(p, 0xc8, 0xbc);
	p = bn_s(p, "\r\n");
	for (int i = 5; i < 13; i++) *p++ = r_reset[i];	/* the BIOS date */
	p = bn_s(p, "-VNB386-RP2350B\r\n");
	*p++ = 2;					/* a second and a half to read it */
	*bn_s(p, "\r\n") = 0;
}
static int banner(void)				/* the flags for r_post: CF finished, ZF wait for the next tick, neither: AL is a character */
{
	if (!M.cfg.post_screen) return F_CF;
	if (!BN.on) {
		bn_build();
		BN.on = 1; BN.pos = 0; BN.li = 0; BN.line[0] = 0; BN.wait = 0;
		BN.slow = M.cfg.post_screen > 1 && r16le(bda + 0x72) != 0x1234;
		BN.k = BN.slow ? 0 : BN.total;
	}
	for (;;) {
		if (BN.slow && r16le(bda + 0x1a) != r16le(bda + 0x1c)) {	/* a key: no more waiting */
			w16le(bda + 0x1a, r16le(bda + 0x1c));
			BN.slow = 0; BN.wait = 0;
			if (BN.k < BN.total) BN.k = BN.total;
		}
		if (BN.wait) {
			u32 t = r32le(bda + 0x6c);
			if (t == BN.tick) return F_ZF;
			BN.tick = t;
			if (--BN.wait) return F_ZF;
		}
		if (BN.line[BN.li]) { set_al(BN.line[BN.li++]); return 0; }
		u8 c = M.cfg.mem[BN_AT + BN.pos];
		if (!c) { BN.on = 0; return F_CF; }
		if (c == 1 && BN.k <= BN.total) {
			char *p = bn_u(bn_s(BN.line, "\rMemory Test : "), BN.k, 6);
			p = bn_s(p, "K");
			if (BN.k == BN.total) { p = bn_s(p, " OK"); BN.k++; }
			else {
				BN.k = BN.k + 512 > BN.total ? BN.total : BN.k + 512;
				BN.wait = 1; BN.tick = r32le(bda + 0x6c);
			}
			*p = 0; BN.li = 0;
			continue;
		}
		BN.pos++;
		if (c == 1) continue;
		if (c == 2) { if (BN.slow) { BN.wait = 27; BN.tick = r32le(bda + 0x6c); } continue; }
		set_al(c);
		return 0;
	}
}
#define EBDA_SEG 0x9fc0
static int post(void)				/* returns the live flags: CF resume, ZF there is a VGA BIOS */
{
	u8 *m = M.cfg.mem, *e = m + EBDA_SEG * 16, how = M.cmos[0x0f];
	int y, mo, d, h, mi, s, wd;
	M.cmos[0x0f] = 0;
	bda = m + 0x400;
	if (how == 5 || how == 0x0a) {			/* back from protected mode by way of a reset */
		if (how == 5) for (int i = 0; i < 2; i++) M.pic[i].isr = 0;
		return F_CF;
	}
	int warm = r16le(bda + 0x72) == 0x1234;
	BN.on = 0;
	memset(m, 0, 0x500);
	memset(e, 0, 1024);
	if (M.cfg.mem_size >= 0x110000) memset(m + 0x100000, 0, 0x10000);	/* DOS=HIGH leaves a VDISK header there; after a restart HIMEM.SYS would then refuse to load */
	e[0] = 1;
	for (int i = 0; i < 0x78; i++) w32le(m + 4 * i, 0xf0000000u | OFF(SL_IRET));
	for (int i = 0x60; i < 0x68; i++) w32le(m + 4 * i, 0);	/* left to programs */
	for (unsigned i = 0; i < sizeof vectors / 2; i++) w32le(m + 4 * vectors[i][0], 0xf0000000u | OFF(vectors[i][1]));
	if (M.cfg.fpu) w32le(m + 4 * 0x75, 0xf0000000u | OFF(SL_75));
	w32le(m + 4 * 0x1d, 0); w32le(m + 4 * 0x1f, 0);
	w32le(m + 4 * 0x1e, 0xf0000000u | (OFF(SL_DATA) + 0x10));
	if (B.hds > 0) w32le(m + 4 * 0x41, 0xf0000000u | (OFF(SL_DATA) + 0x20));
	if (B.hds > 1) w32le(m + 4 * 0x46, 0xf0000000u | (OFF(SL_DATA) + 0x30));

	w16le(bda + 0x0e, EBDA_SEG);
	w16le(bda + 0x10, 0x0025 | (M.cfg.fpu ? 2 : 0) | (B.floppies - 1) << 6);	/* floppies, PS/2 mouse, 80 x 25 colour; no FPU, no COM, no LPT */
#ifdef PC_COM1
	if (uart_there()) { w16le(bda, 0x3f8); bda[0x11] |= 2; bda[0x7c] = 1; }
#endif
	w16le(bda + 0x13, 639);
	w16le(bda + 0x1a, 0x1e); w16le(bda + 0x1c, 0x1e); w16le(bda + 0x80, 0x1e); w16le(bda + 0x82, 0x3e);
	w16le(bda + 0x72, warm ? 0x1234 : 0);
	bda[0x75] = B.hds;
	bda[0x8f] = 0x07 | (B.floppies > 1 ? 0x70 : 0);
	bda[0x90] = 0x17; bda[0x91] = B.floppies > 1 ? 0x17 : 0;
	bda[0x96] = 0x10; bda[0x97] = 0x10;			/* 101-key keyboard */
	secs_to_date(rtc_seconds(), &y, &mo, &d, &h, &mi, &s, &wd);
	w32le(bda + 0x6c, (u32)(((u64)((h * 60 + mi) * 60 + s) * 1193182) >> 16));

	pic_bios_setup();
	io_bios_timer();
	kbc_bios_enable();
	B.waiting = 0; B.pkn = 0; B.fchanged = 0; B.seeking = 0;
	if (M.cfg.vga_rom && M.cfg.vga_rom_size > 2 && M.cfg.vga_rom[0] == 0x55 && M.cfg.vga_rom[1] == 0xaa) return F_ZF;
	return 0;					/* then INT 10h is ours */
}

/* ---- the port write ---- */
void bios_out(int port)
{
	unsigned sv = port - PC_BIOS_PORT;
	cpui386_get_state(M.cpu, &S);
	/* only from our ROM, in real or virtual 8086 mode; anyone else's write does nothing. (Not checked by address: a CPU
	 * core need not have the instruction pointer up to date inside a callback.) */
	if (S.seg[CS] != 0xf000 || ((S.cr0 & 1) && !(S.flags & F_VM))) { pc_log('w', port, S.gpr[AX]); return; }
	M.n.bios_calls++;
	M.n.bios_by_service[sv]++;
	int r = DONE;
	switch (sv) {
	case SV_TOUCH:				/* the address to touch into DS:SI; ZF = it will be written */
		if (B.touch < 0x100000) { cpui386_load_seg(M.cpu, DS, B.touch >> 4); set16(SI, B.touch & 15); }
		else { cpui386_load_seg(M.cpu, DS, 0xffff); set16(SI, B.touch - 0xffff0); }
		cpu_setflags(M.cpu, B.touch_w ? F_ZF : 0, B.touch_w ? 0 : F_ZF);
		return;
	case SV_POST: r = (u16)S.gpr[AX] == 0xba00 ? banner() : post(); cpu_setflags(M.cpu, r, (F_CF | F_ZF) & ~r); return;
	case SV_19: r = int19(); break;
	case SV_09: r = int09(); break;
	case SV_74: r = int74(); break;
	default:
		if (!(cfl = lin(seg_lin(SS, S.gpr[SP] + 4), 1))) { r = TOUCH; break; }
		switch (sv) {
		case SV_10: r = int10(); break;
		case SV_13: r = int13(); pc_catch_up(); break;
#ifdef PC_COM1
		case SV_14: r = int14(); break;
#else
		case SV_14: set16(AX, 0x8000 | AL_); break;		/* no serial port: time-out */
#endif
		case SV_15: r = int15(); break;
		case SV_16: r = int16(); break;
		case SV_17: set_ah(0x01); break;			/* no printer: time-out */
		case SV_1A: r = int1a(); break;
		}
	}
	if (r < DONE) M.n.bios_retries++;
	switch (r) {
	case DONE: cpu_setflags(M.cpu, F_ZF, F_CF); break;
	case DONE_C: cpu_setflags(M.cpu, F_ZF | F_CF, 0); break;
	case TOUCH: cpu_setflags(M.cpu, 0, F_ZF | F_CF); break;
	case WAIT: cpu_setflags(M.cpu, F_CF, F_ZF); break;
	}
}
