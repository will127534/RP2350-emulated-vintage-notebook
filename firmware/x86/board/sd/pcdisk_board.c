/* pcdisk_board.c: what pcdisk.c needs of the notebook: the card's socket, a few lines of text on the panel, the power switch */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/structs/io_bank0.h"
#include "hw_config.h"
#include "diskio.h"
#include "pcdisk.h"
#if PANEL
#include "panel.h"
#endif
#define CD_N 32		/* GPIO_SD_CD_N: low = card in */

bool pcdisk_hw_in(void) { return !gpio_get(CD_N); }
void *pcdisk_hw_fs(void) { return &sd_get_by_num(0)->fatfs; }
/* the pin's rising edge is remembered by the chip itself, however short, without an interrupt */
bool pcdisk_hw_was_out(void) { return io_bank0_hw->intr[CD_N / 8] >> 4 * (CD_N % 8) & GPIO_IRQ_EDGE_RISE; }
void pcdisk_hw_fresh(void) { gpio_acknowledge_irq(CD_N, GPIO_IRQ_EDGE_RISE); }
uint32_t pcdisk_hw_us(void) { return time_us_32(); }
void pcdisk_hw_restart(void)
{
	static bool ready;
	if (!ready) { set_spi_dma_irq_channel(false, false); sd_init_driver(); ready = true; }	/* DMA_IRQ_0 of this core, the machine's; as the Mac's sd_disks.c */
	sd_get_by_num(0)->m_Status |= STA_NOINIT;
}
void __not_in_flash_func(pcdisk_poll)(void)
{
	if (gpio_get(CD_N) && !pcdisk_gone && pcdisk_stat.sectors) { pcdisk_gone = 1; pcdisk_stat.lost++; }
	if (pcdisk_stop) pcdisk_park();
	if (pcdisk_req.go) pcdisk_request();
	if (pcdisk_xfer.go) pcdisk_service();
}

/* ---- text on the panel, before the PC runs ---- */
extern uint8_t frame[60000];
static const uint8_t *font;
void pcdisk_screen(const uint8_t *rom, uint32_t size)	/* the 8 x 16 letters of the VGA BIOS: found by its capital A */
{
	static const uint8_t A[16] = { 0, 0, 0x10, 0x38, 0x6c, 0xc6, 0xc6, 0xfe, 0xc6, 0xc6, 0xc6, 0xc6, 0, 0, 0, 0 };
	for (uint32_t i = 'A' * 16; !font && i + 3056 < size; i++) if (rom[i + 3] == 0x38 && !memcmp(rom + i, A, 16)) font = rom + i - 'A' * 16;
}
void pcdisk_hw_say(int line, const char *t)
{
	int y = 200 + line * 24;
	if (!font) return;
	if (!line) memset(frame, 0, sizeof frame);
	for (int x = 8; *t && x < 98; t++, x++)
		for (int i = 0; i < 16; i++) frame[(y + i) * 100 + x] = font[(uint8_t)*t * 16 + i];
#if PANEL
	if (line) panel_changed(y, y + 15); else panel_changed(0, 599);
#endif
}
void pcdisk_notice(void)
{
	const char *w;
	switch (pcdisk_stat.state) {
	case PD_NO_CARD: w = "No SD card in the notebook."; break;
	case PD_NO_MOUNT: w = "The SD card cannot be read."; break;
	case PD_FULL: w = "The SD card has less than 80 MB free."; break;
	case PD_NOT_A_DISK: w = "PC/WIN31.HDD on the SD card is not a PC disk."; break;
	case PD_CUT: w = "Drive C: on the SD card is half written: its transfer from the Pi was cut off."; break;
	case PD_NO_SOURCE: w = "Drive C: cannot be made: the disk in flash is not this program's."; break;
	case PD_IO: w = "The SD card gave an error."; break;
	default: return;
	}
	pcdisk_hw_say(0, w);
	pcdisk_hw_say(2, "The PC runs from its built-in disk.");
	pcdisk_hw_say(3, "What you save now is lost when you switch off.");
	busy_wait_ms(3000);
}

/* The slide switch went off (panel/power_monitor.c, core 0): the supply holds about a second more. The machine's core ends the card command
 * it is in and begins no other; the panel goes to standby meanwhile. Waits, because the switch may come back on and restart the chip. */
#if PANEL
void __real_video_standby(void);
void __wrap_video_standby(void)
{
	pcdisk_stop = 1;
	uint32_t t = time_us_32();
	__real_video_standby();
	while (!pcdisk_stat.parked && time_us_32() - t < 700000u) tight_loop_contents();
}
#endif
