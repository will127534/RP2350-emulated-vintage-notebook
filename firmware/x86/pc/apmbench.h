/* apmbench.h: pcbench's side of the APM BIOS (PC_APM): option -bat and command bat, and the command apm */
#include "apm.h"
/* "57", "57 ac", "57 chg", "8 bat 25": percent (-1 = not known), on what, minutes left */
static void bat_set(const char *a)
{
	int pc = -1, mi = -1; char how[8] = "bat";
	sscanf(a, "%d%*[ ,]%7[a-z]%*[ ,]%d", &pc, how, &mi);
	pc_power(pc, how[0] == 'a' || how[0] == 'c' ? 1 : how[0] == 'b' ? 0 : -1, how[0] == 'c', mi);
}
static void apm_show(char *s, uint64_t us, uint64_t insn)	/* and what was new since the last time */
{
	static pc_apm_stat_t o; static uint64_t ous, oin;
	pc_apm_stat_t n = pc_apm_stat;
	if (n.since_ms != o.since_ms) memset(&o, 0, sizeof o);
	double dt = us - ous + 1e-9, r = (n.rest_ms - o.rest_ms) * 1000.0 + n.rest_us - (double)o.rest_us;
	s += sprintf(s, "ok apm connect %u version %x, idle calls %u (rested %u, at once %u), naps %u, protected-mode calls %u, errors %u last %04x, events %u; at rest %.1f s, %u wakes; since the last look %.3f s: at rest %.1f %%, %.3f M instructions/s, idle +%u; calls",
		n.connect, n.version, n.calls[5], n.rests, n.skips, n.naps, n.pm_calls, n.errors, n.last_error, n.events, n.rest_ms / 1e3, n.halts, dt / 1e6, 100 * r / dt, (insn - oin) / dt, n.calls[5] - o.calls[5]);
	for (int i = 0; i < 16; i++) if (n.calls[i]) s += sprintf(s, " %02x:%u", i, n.calls[i]);
	strcpy(s, "\n");
	o = n; ous = us; oin = insn;
}
