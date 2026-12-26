/* dual.h: Mac and PC in one flash. What the chooser, the installer (dual.py) and a machine that wants to restart into the other one agree on. README.md */
#ifndef DUAL_H
#define DUAL_H
#include <stdint.h>
#define CHOOSER_AT	0x10fe0000u	/* the chooser's program, at most 120 KB */
#define INFO_AT		0x10ffe000u	/* struct dual_info, written by dual.py */
#define LAST_AT		0x10fff000u	/* one sector, a log of the last choices: LAST_MARK | machine, one word each, the last one counts */
#define LAST_MARK	0xc0de0000u
#define INFO_MAGIC	0x4c415544u	/* "DUAL" */
struct dual_info {
	uint32_t magic;
	uint32_t mac_reset;		/* the Mac's own reset handler: the word at 10000004 points to the chooser instead */
	uint32_t pc_at, pc_size;	/* flash offset and room of the PC's image, whole 4 KB; it is linked for 10000000 and moved by the QMI's address translation */
	uint32_t check;			/* the four before it, xor, and ~ */
};
enum { M_MAC, M_PC };

/* A request to start a machine lives in two watchdog scratch registers over a watchdog reset (the boot ROM uses only 4 to 7):
 * scratch[2] = the machine, + REQ_KEEP: and remember it as the last choice; scratch[3] = the same ^ REQ_MAGIC.
 * So "restart into the other one" is, in either firmware, on core 0:
 *	video_standby();	(the panel wants its switch-off sequence, as when the slide switch goes off)
 *	dual_restart(REQ_KEEP | M_MAC);	(or M_PC; or REQ_MENU)
 * Without the chooser in flash that is an ordinary restart. */
#define REQ_MAGIC	0x3b86c0a5u
#define REQ_KEEP	0x100u
#define REQ_MENU	0x200u		/* alone: the menu, whatever the keys */
#define REQ_BY_MENU	0x400u		/* with REQ_KEEP, the chooser's own: chosen in the menu, so ST_KEYS says WHY_MENU and the PC shows its start-up screen at leisure */
#ifdef DUAL_RESTART
#include "hardware/watchdog.h"
static inline void dual_restart(uint32_t what)	/* REQ_KEEP | M_MAC, REQ_KEEP | M_PC or REQ_MENU */
{
	watchdog_hw->scratch[2] = what;
	watchdog_hw->scratch[3] = what ^ REQ_MAGIC;
	watchdog_reboot(0, 0, 10);
	for (;;) {}
}
#endif

/* For the probe: what the chooser did, in POWMAN scratch registers (they outlive resets; both firmwares count their starts in [0]) */
#define ST_SEEN		4	/* ms until the keyboard answered << 16 | ms the chooser took; ffff = no answer */
#define ST_KEYS		5	/* first key's HID usage | modifiers << 8 | why << 16 (enum) | machine << 24 */
#define ST_RUNS		6	/* times the chooser looked at the keys */
#define ST_TRIED	7	/* REQ_MAGIC ^ machine while a restart is under way: if the request got lost, start without one */
enum { WHY_LAST = 1, WHY_KEY, WHY_MENU, WHY_MENU_TIME, WHY_ASKED };
#endif
