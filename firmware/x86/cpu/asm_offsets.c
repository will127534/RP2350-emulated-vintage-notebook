/* asm_offsets.c: compiled to assembly only; cc_core.sh turns the marked lines into asm_offsets.h for fast.S */
#include "vnb386.h"
#define D(n, v) __asm__("\n@@ " #n " %c0" : : "i"((int)(v)))
#define C(f) D(C_##f, offsetof(struct CPUI386, f))
void offsets(void)
{
	C(res); C(aux); C(fl); C(pcbase); C(page); C(pgsize); C(pc0); C(lim); C(left); C(tlb); C(asz); C(dasz);
	C(segD); C(segS); C(rep); C(spm); C(eipm); C(cpl); C(next_ip); C(cyc_end); C(intr); C(ea_tab); C(ea_tabw); C(ea16); C(ea32); C(asm_v); C(cr0); C(segok); C(dc); D(DC_BITS, __builtin_ctz(DC_N)); D(DC_SIZE, sizeof(((struct CPUI386 *)0)->dc[0])); D(S_ATTR, offsetof(Seg, attr)); C(mem); C(low_max); C(ram_end); C(ram_lim); C(cp_la); C(cp_host); C(trap); C(ip);
	D(C_SEG_ES, offsetof(struct CPUI386, seg[ES])); D(C_SEG_CS, offsetof(struct CPUI386, seg[CS]));
	D(C_SEG_SS, offsetof(struct CPUI386, seg[SS])); D(C_SEG_DS, offsetof(struct CPUI386, seg[DS]));
	D(C_SEG_FS, offsetof(struct CPUI386, seg[FS])); D(C_SEG_GS, offsetof(struct CPUI386, seg[GS]));
	D(S_SIZE, sizeof(Seg)); D(S_HB, offsetof(Seg, hb)); D(S_WO, offsetof(Seg, wo)); D(S_WN, offsetof(Seg, wn)); D(S_WH, offsetof(Seg, wh));
	D(S_BASE, offsetof(Seg, base)); D(S_RTOP, offsetof(Seg, rtop)); D(S_WTOP, offsetof(Seg, wtop)); D(S_SEL, offsetof(Seg, sel));
	D(T_RTAG, offsetof(Tlb, rtag)); D(T_WTAG, offsetof(Tlb, wtag)); D(T_ADD, offsetof(Tlb, add)); D(T_SHIFT, __builtin_ctz(sizeof(Tlb)));
	D(TLB_BITS, VNB386_TLB_BITS);
	C(codek); C(idt_base); C(miss_at); C(hole_pa); C(hole_len); C(pd); C(tlbmap); C(l2key); C(l2); D(L2_BITS, VNB386_L2_BITS); D(L2_SIZE, sizeof(L2e)); C(flmask); C(cr2); C(cr3); C(cb);
	D(CB_IO, offsetof(CPU_CB, io)); D(CB_R8, offsetof(CPU_CB, io_read8)); D(CB_W8, offsetof(CPU_CB, io_write8)); D(S_LIMIT, offsetof(Seg, limit));
	C(win); D(W_PA, offsetof(memwin_t, pa)); D(W_HOST, offsetof(memwin_t, host)); D(W_DIRTY, offsetof(memwin_t, dirty)); D(W_SHIFT, offsetof(memwin_t, shift));
	D(W_DSHIFT, offsetof(memwin_t, dshift)); D(W_SIZE, offsetof(memwin_t, size));
	D(CB_IOMEM, offsetof(CPU_CB, iomem)); D(CB_MR8, offsetof(CPU_CB, iomem_read8)); D(CB_MW8, offsetof(CPU_CB, iomem_write8)); D(CB_MR16, offsetof(CPU_CB, iomem_read16));
	D(CB_MW16, offsetof(CPU_CB, iomem_write16)); D(CB_MR32, offsetof(CPU_CB, iomem_read32)); D(CB_MW32, offsetof(CPU_CB, iomem_write32));
}
