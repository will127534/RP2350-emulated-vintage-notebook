/* apm_bios.h: the APM BIOS, part of bios.c (see apm.h).
 * Written from what the clients ask for: POWER.DRV and VPOWERD.386 of Windows 3.1, POWER.EXE of MS-DOS 6.22.
 *
 * Idle (5305h) rests until the next interrupt. Nobody may lose an interrupt that comes between the guest's last look at its queue and the rest:
 * so an idle call returns at once if any interrupt was taken since the last idle call came back; the guest then looks again and calls again.
 *   INT 15h: the stub's own STI, HLT (contract WAIT in bios.c). In a DOS box Windows sees the HLT and gives the time to others.
 *   Protected-mode entry (ROM table r_apm): at ring 0 STI, HLT, the host having cleared IF together with its answer; elsewhere (Windows'
 *   standard mode, ring 1) HLT is forbidden: the stub asks again and again, and pc_run does not run the CPU at all until an interrupt is there.
 *
 * MS-DOS makes no idle call and does not halt: COMMAND.COM and most programs ask INT 16h for a key again and again. (POWER.EXE turns that into idle
 * calls, but takes 4.6 KB and stops LSPPP.) apm_poll() sees it: registers and number of instructions between repeat themselves (a round has up to 8
 * questions), 16 times running, no interrupt and no port access between, and nothing else for 3 s. Then the CPU stands still from the end of the slice for 4 ms at most, or until an
 * interrupt. The guest sees nothing of it but a slower CPU: no flag, no HLT. */
#include "apm.h"

pc_apm_stat_t pc_apm_stat;
#define A pc_apm_stat
static volatile u32 apm_power = 0xffff03ff;	/* one word: written by the front-end's other core */
static struct {
	u32 seen;			/* M.n.irqs when the last idle call came back */
	u8 rest15, rest_pm, spin;	/* an idle call is resting: INT 15h, protected mode, the latter by asking again */
	u8 disabled, low_told, conn11;
	u32 told;			/* the power word when "power status change" was given last */
	u64 from;
	u32 poll_at, poll_h[8], poll_irqs, poll_ports;	/* the last questions for a key */
	u8 poll_i, poll_lag, poll_n, poll_miss;
	u32 poll_other; u64 busy;	/* when anything else happened last */
	u32 nap_irqs; u64 nap_end;
} apm;
extern u32 vnb386_current_ip(CPUI386 *cpu, u32 *cs) __attribute__((weak));	/* ../cpu/vnb386_ext.h; tiny386's CPU has it not */

void pc_power(int percent, int mains, int charging, int minutes)
{
	u32 p = percent < 0 ? 0xff : percent > 100 ? 100 : percent;
	apm_power = p | (mains < 0 ? 3u : !!mains) << 8 | (u32)(charging > 0) << 10 | (minutes < 0 || minutes > 0x7ffe ? 0xffffu : (u32)minutes) << 16;
}
u8 apm_at_rest, apm_pausing;
u32 apm_free_ports, apm_other_irqs;
volatile u32 pc_apm_nap_after_ms = 3000;
void apm_reset(void) { memset(&apm, 0, sizeof apm); memset(&A, 0, sizeof A); apm_at_rest = apm_pausing = 0; apm.told = apm_power; apm.busy = now_us(); A.version = 0x100; A.since_ms = (u32)(now_us() / 1000); }

static int apm_idle_now(void)			/* 1: do not rest, look again first */
{
	if (!M.pic_out && M.n.irqs == apm.seen) return 0;
	apm.seen = M.n.irqs;
	return 1;
}
static int apm_event(void)			/* 0 = none */
{
	u32 p = apm_power, pc = p & 0xff, mains = p >> 8 & 3;
	if (mains == 0 && pc <= PC_APM_LOW) { if (!apm.low_told) { apm.low_told = 1; return 5; } }
	else if (mains == 1 || (pc >= PC_APM_LOW + 5 && pc <= 100)) apm.low_told = 0;
	/* 1.1 only: battery level, mains or charging has changed */
	if (apm.conn11 && (p ^ apm.told) & 0x7ff) { apm.told = p; return 6; }
	return 0;
}
/* everything but idle. The registers are changed; returns 0 or the error for AH */
static int apm_fn(void)
{
	u16 bx = REG16(BX), cx = REG16(CX);
	u8 al = AL_;
	if (al < 0x10 && al != 0x06 && al != 0x0b && bx != 0 && bx != 1 && bx != 0xffff) return 0x09;
	switch (al) {
	case 0x00:				/* is it there */
		set16(AX, 0x0101); set16(BX, 0x504d);	/* "PM" */
		set16(CX, 3 | apm.disabled << 3);	/* 16- and 32-bit entry; idle stops the clock, does not slow it */
		return 0;
	/* Connecting never fails for "already connected": a guest that was stopped, or Windows after POWER.EXE, takes over */
	case 0x01: A.connect = 1; break;
	case 0x02:
		A.connect = 2;
		set16(AX, 0xf000); set16(BX, OFF(SL_APM)); set16(CX, 0x40); set16(SI, 0xffff); set16(DI, 0x100);
		return 0;
	case 0x03:
		A.connect = 3;
		set16(AX, 0xf000); set32(BX, OFF(SL_APM)); set16(CX, 0xf000); set16(DX, 0x40); set16(SI, 0xffff); set16(DI, 0x100);
		return 0;
	case 0x04: if (!A.connect) return 0x03; A.connect = 0; A.version = 0x100; apm.conn11 = 0; break;
	case 0x06: break;			/* CPU busy: it always runs at full speed */
	case 0x07: if (cx) return 0x60; break;	/* stand-by, suspend, off: the switch on the notebook does that */
	case 0x08: if (cx > 1) return 0x0a; apm.disabled = !cx; break;
	case 0x09: apm.disabled = 0; break;
	case 0x0a: {
		u32 p = apm_power, pc = p & 0xff, mains = p >> 8 & 3, chg = p >> 10 & 1;
		u8 st = chg ? 3 : pc == 0xff ? 0xff : pc > 32 ? 0 : pc > PC_APM_LOW ? 1 : 2;
		set16(BX, (mains == 3 ? 0xff : mains) << 8 | st);
		if (apm.conn11) {
			set16(CX, (st == 0xff ? 0xff : 1 << st) << 8 | pc);
			set16(DX, p >> 16 == 0xffff ? 0xffff : 0x8000 | p >> 16);
		} else set16(CX, (cx & 0xff00) | pc);
		break; }
	case 0x0b: {
		int e = apm_event();
		if (!e) return 0x80;
		A.events++;
		set16(BX, e);
		if (apm.conn11) set16(CX, 0);
		break; }
	case 0x0c: set16(CX, 0); break;		/* ready */
	case 0x0d: if (cx > 1) return 0x0a; break;
	case 0x0e:				/* the driver's version: the smaller of the two counts */
		apm.conn11 = cx >= 0x0101; apm.told = apm_power;
		A.version = apm.conn11 ? 0x101 : 0x100;
		set16(AX, A.version);
		return 0;
	case 0x0f: if (cx > 1) return 0x0a; break;
	default: pc_log('b', 0x1500 | AH_, REG16(AX)); return 0x86;
	}
	set_ah(0);
	return 0;
}
static int apm_do(void)				/* returns 1 with the error in AH */
{
	int al = AL_, e = apm_fn();
	A.power = apm_power;
	if (!e) return 0;
	if (e != 0x80) { A.errors++; A.last_error = al << 8 | e; }
	set_ah(e);
	return 1;
}
static int int15_apm(void)
{
	if (!apm.rest15 || AL_ != 5) A.calls[AL_ & 15]++;
	if (AL_ == 5) {
		if (!apm.rest15 && !apm_idle_now()) { apm.rest15 = 1; A.rests++; return WAIT; }
		if (!apm.rest15) A.skips++;
		apm.rest15 = 0; apm.seen = M.n.irqs;
		set_ah(0); ret_cf(0);
		return DONE;
	}
	ret_cf(apm_do());
	return DONE;
}
/* the write of r_apm. Live flags: ZF=1 done, CF = the answer's; ZF=0 CF=0: STI, HLT, ask again; ZF=0 CF=1: ask again */
void apm_port(void)
{
	cpui386_get_state(M.cpu, &S);
	if (!(S.cr0 & 1) || (S.flags & F_VM) || A.connect < 2 || (vnb386_current_ip && vnb386_current_ip(M.cpu, NULL) != OFF(SL_APM))) {
		pc_log('w', PC_APM_PORT, S.gpr[AX]);
		return;
	}
	int again = apm.rest_pm && AH_ == 0x53 && AL_ == 5;
	if (!again) { A.calls[AL_ & 15]++; A.pm_calls++; }
	if (AH_ == 0x53 && AL_ == 5) {
		if (again ? !M.pic_out && M.n.irqs == apm.seen : !apm_idle_now()) {
			if (!again) { apm.rest_pm = 1; A.rests++; }
			if (!(S.seg[CS] & 3) && (S.flags & F_IF)) cpu_setflags(M.cpu, 0, F_ZF | F_CF | F_IF);
			else { apm.spin = apm_pausing = 1; cpu_setflags(M.cpu, F_CF, F_ZF); }
			return;
		}
		if (!again) A.skips++;
		apm.rest_pm = apm.spin = 0; apm.seen = M.n.irqs;
		set_ah(0);
		cpu_setflags(M.cpu, F_ZF, F_CF);
		return;
	}
	int e = 0;
	if (AH_ != 0x53) { e = 1; set_ah(0x86); } else e = apm_do();
	cpu_setflags(M.cpu, F_ZF | (e ? F_CF : 0), e ? 0 : F_CF);
}
int apm_resting(void)
{
	if (!M.pic_out && ((apm.spin && M.n.irqs == apm.seen) || (apm.nap_end && M.n.irqs == apm.nap_irqs && now_us() < apm.nap_end))) return 1;
	apm.nap_end = 0;
	apm_pausing = apm.spin;
	return 0;
}
u32 apm_nap_left(void) { s64 d = apm.nap_end ? (s64)(apm.nap_end - now_us()) : 10000; return d < 1 ? 1 : d > 10000 ? 10000 : d; }
/* INT 16h/01h, 11h, 21h found no key */
#define POLL_FAR 1000			/* instructions between two questions; more is work */
#define POLL_SAME 16
#define NAP_US 4000
static void apm_poll(void)
{
	if ((S.flags & F_VM) || apm.disabled) return;	/* in a DOS box Windows does this itself */
	u32 at = (u32)cpui386_get_cycle(M.cpu), gap = at - apm.poll_at, h = gap, ports = M.n.port_reads + M.n.port_writes - M.n.bios_calls - apm_free_ports;
	u32 irqs = M.n.irqs - apm.poll_irqs, dp = ports - apm.poll_ports, other = apm_other_irqs + M.n.disk_reads + M.n.disk_writes;
	int i = apm.poll_i++ & 7;
	for (int k = 0; k < 8; k++) h = (h << 5 | h >> 27) ^ S.gpr[k] * 0x9e3779b1u;
	if (other != apm.poll_other || dp > 4 * irqs || gap > 20 * POLL_FAR) apm.busy = now_us();	/* the timer's interrupt alone, with its few port accesses, is no sign of life */
	if (irqs || dp || gap > POLL_FAR || h != apm.poll_h[(i - apm.poll_lag) & 7]) {
		apm.poll_n = 0;
		if (++apm.poll_miss > 100) { apm.poll_miss = 0; apm.busy = now_us(); }
		for (int l = 1; l <= 8; l++) if (h == apm.poll_h[(i - l) & 7]) { apm.poll_lag = l; break; }
	} else if (apm.poll_n < POLL_SAME) apm.poll_n++;
	else if (!apm.nap_end) {
		u64 t = now_us();
		apm.poll_miss = 0;
		if (pc_apm_nap_after_ms != ~0u && t - apm.busy >= (u64)pc_apm_nap_after_ms * 1000) { apm.nap_irqs = M.n.irqs; apm.nap_end = t + NAP_US; apm_pausing = 1; A.naps++; }
	}
	apm.poll_h[i] = h; apm.poll_at = at; apm.poll_irqs = M.n.irqs; apm.poll_ports = ports; apm.poll_other = other;
}

/* pc_run tells when it says "nothing to do" and when it is called again: the time between is rest */
void apm_rest_begin(void) { apm_at_rest = 1; A.halts++; apm.from = now_us(); }
void apm_rest_end(void)
{
	u32 us = A.rest_us + (u32)(now_us() - apm.from);
	A.rest_ms += us / 1000; A.rest_us = us % 1000;
	apm_at_rest = 0;
}
#undef A
