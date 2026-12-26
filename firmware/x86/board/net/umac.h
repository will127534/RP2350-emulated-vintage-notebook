/* umac.h: stands in for the Mac emulator's header, so that wifi_link.c needs no change: it hands its four functions to umac_set_serial() (net.c) */
#ifndef NET_UMAC_H
#define NET_UMAC_H
#include <stdint.h>
struct umac_serial {
	int (*tx_space)(void);
	void (*tx)(uint8_t d);
	int (*rx_avail)(void);
	uint8_t (*rx)(void);
};
void umac_set_serial(const struct umac_serial *s);
#endif
