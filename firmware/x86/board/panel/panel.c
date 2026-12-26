/* panel.c: see panel.h */
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hw.h"
#include "video.h"
#include "power_monitor.h"
#include "menubar_battery.h"
#include "wifi_link.h"
#include "panel.h"

/* What video_ls060.c takes from the rest of the Mac firmware */
volatile uint8_t umac_fb_dirty[128];		/* the picture in blocks of 512 bytes: b * 512 - 4 .. b * 512 + 511 */
volatile uint32_t debug_core1_stage = 7;	/* 7: the machine draws; the driver looks at the changed strips only (the first picture is always whole) */
void menubar_status_draw(uint8_t *frame, uint32_t left, uint32_t right, int wifi) { (void)frame; (void)left; (void)right; (void)wifi; }	/* no Mac menu bar */
int wifi_link_bars(void) { return -1; }
extern volatile uint32_t debug_lcd_frames_sent;
void video_task(void);

volatile uint32_t panel_hold;

/* The notebook's part of the Mac firmware's io_init() and usb_role_init() (main.c), the same pins in the same state when the panel is switched on */
void panel_pins(void)
{
	gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
	gpio_init(GPIO_ESP_EN);			/* ESP32-C3 held off */
	gpio_set_dir(GPIO_ESP_EN, GPIO_OUT);
	gpio_put(GPIO_ESP_EN, 0);
	static const uint in_pullup[] = { GPIO_SD_CD_N, GPIO_TP_CLICK_N }, in[] = { GPIO_PWR_INT_N, GPIO_LID_N, GPIO_TP_INT },
		sd_pullup[] = { GPIO_SD_CMD, GPIO_SD_D0, GPIO_SD_D1, GPIO_SD_D2 }, adc[] = { GPIO_PWR_SW_SENSE, GPIO_VCELL_L, GPIO_VCELL_R };
	for (uint i = 0; i < count_of(in_pullup); i++) { gpio_init(in_pullup[i]); gpio_set_dir(in_pullup[i], GPIO_IN); gpio_pull_up(in_pullup[i]); }
	for (uint i = 0; i < count_of(in); i++) { gpio_init(in[i]); gpio_set_dir(in[i], GPIO_IN); gpio_disable_pulls(in[i]); }
	for (uint i = 0; i < count_of(sd_pullup); i++) gpio_pull_up(sd_pullup[i]);
	gpio_pull_up(GPIO_USB_ID);
	for (uint i = 0; i < count_of(adc); i++) { gpio_set_function(adc[i], GPIO_FUNC_NULL); gpio_disable_pulls(adc[i]); gpio_set_input_enabled(adc[i], false); }
	gpio_init(GPIO_USB_ID);
	gpio_set_dir(GPIO_USB_ID, GPIO_IN);
	gpio_pull_up(GPIO_USB_ID);
	gpio_init(GPIO_USB_HOST_EN);		/* USB host power off, as the pull-down holds it */
	gpio_set_dir(GPIO_USB_HOST_EN, GPIO_OUT);
	gpio_put(GPIO_USB_HOST_EN, 0);
	power_monitor_init();
}

void panel_start(uint8_t *frame) { video_init((uint32_t *)frame); }

void __not_in_flash_func(panel_changed)(int y0, int y1)
{
	if (y0 < 0 || y1 < y0) return;
	__dmb();				/* the dots first, then the flags: the driver clears a flag before it reads */
	for (uint32_t b = (uint32_t)y0 * 100u / 512u; b <= ((uint32_t)y1 * 100u + 99u) / 512u; b++) umac_fb_dirty[b] = 1;
}

int __not_in_flash_func(panel_poll)(void)
{
	static uint32_t sent; static bool resting;
	power_monitor_poll();
	if (!panel_hold) resting = false;
	if (resting) return 0;
	video_task();
	uint32_t n = debug_lcd_frames_sent;
	if (n == sent) return 0;
	sent = n;
	resting = panel_hold;			/* only here: no load is under way, the pins are the SIO's */
	return 1;
}
