/* setup.h: the way from the set-up program in the PC (setupapp/NOTEBOOK.C) to the ESP32: two private I/O ports.
 *
 * The program (core 1) writes one request, core 0 does it at its next round and leaves the answer; nobody waits inside the emulator.
 *   E0h write 0: begin a request (whatever lay there is wiped); 1: the request is complete.
 *   E0h read  0 nothing asked, 1 working, 2 answer ready. FFh: no such device (firmware without SETUPAPP).
 *   E1h write: next byte of the request. read: next byte of the answer (0 behind its end).
 * Request: operation, its bytes, check. Answer: operation, result, its bytes, check. Check: all bytes together are 0 mod 256, so that two
 * programs in two DOS boxes cannot mix a request. Results: 0 done / sent, 1 the link takes nothing now, 2 busy with the last one, 3 not understood.
 *
 *   0 hello                  'V' 'N' 'B' '1', networks at most, mice at most
 *   1 state                  Wi-Fi: heard (0 the modem does not answer, 1 yes, 2 nothing heard yet), status (3 joined, 1 not found, 4 password, 5 lost, 6 not joined),
 *                              rssi, address (4), what is going on (SU_...), how the last search and the last join ended (SU_END_...), length, name (32);
 *                            mouse: heard, state, why (panel/wifi_link.h), rssi, what is going on, how the last search ended, length, name (32)
 *                            Asking makes the firmware ask the ESP32, at most once a second.
 *   2 search networks        3 network <i>: how many there are, rssi, open, length, name (32)
 *   4 join <len> name <len> password      5 forget the network
 *   6 search mice            7 mouse <i>: how many, rssi, kind (1 = says it is a mouse), length, name (32)
 *   8 pair <i>               9 forget the mouse
 *  10 <1|0>                  while 1 the firmware's key log for the probe notes no keys (a password is being typed); ends by itself after 10 minutes
 *
 * The password: in req[], then in pend[] until no answer to an older question is on its way (3 s at most), then in the link's send ring until it has gone out; all are wiped. No counter tells anything about it. */
#ifndef SETUP_H
#define SETUP_H
#include <stdbool.h>
#include <stdint.h>

enum { SU_IDLE, SU_SEARCH, SU_JOIN, SU_FORGET, SU_PAIR };	/* what is going on */
enum { SU_END_NONE, SU_END_OK, SU_END_PASSWORD, SU_END_NOT_FOUND, SU_END_FAILED, SU_END_SILENT };	/* SILENT: the modem did not answer */

uint8_t setup_in(int port);			/* core 1: ../../pc/machine.c, with PC_SETUP */
void setup_out(int port, uint8_t v);
void setup_poll(void);				/* core 0, in net_poll() */
bool setup_quiet(void);				/* core 0: 1 = the ESP32 is busy with a search or a join and takes no questions (its queue holds four) */

struct setup_stat {				/* for the probe: pc.py setup */
	volatile uint32_t requests, bad, refused;
	volatile uint32_t searches, joins, forgets, finds, pairs, mouse_forgets;	/* sent to the ESP32 */
	volatile uint32_t end_search, end_join, end_find;	/* SU_END_... of the last one */
	volatile uint32_t doing, doing_bt, networks, mice;
	volatile uint32_t late_max;			/* longest from request to answer as core 0 sees it, us */
};
extern struct setup_stat setup_stat;
#endif
