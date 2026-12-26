/*
 * Keyboard firmware loader (notebook board): when the keyboard's STM32F042 shows up in ST's USB DFU bootloader (0483:df11),
 * load the QMK image this firmware carries (include/kbd_fw.h) with the DfuSe protocol (ST AN3156) and start it.
 *
 * The keyboard gets into its bootloader by Esc held at power-on (QMK bootmagic) or, with the vnb keymap, by keyboard LED report
 * 0xF0 (hid_kbd_bootloader()). Runs on core 0 from the USB task; blocking control transfers, a few seconds, once.
 */
#include <string.h>
#include "pico/stdlib.h"
#include "tusb.h"
#include "kbd_fw.h"

#define DFU_DNLOAD      1
#define DFU_UPLOAD      2
#define DFU_GETSTATUS   3
#define DFU_CLRSTATUS   4
#define DFU_ABORT       6
#define ST_FLASH        0x08000000u
#define PAGE            1024u

/* for the debugger: devices seen (vid << 16 | pid), and the loader's progress */
volatile uint32_t kbd_dfu_seen[8], kbd_dfu_seen_n;
volatile uint32_t kbd_dfu_state;        /* 0 idle, 1 found, 2 erasing, 3 writing, 4 verifying, 5 started, 9 failed */
volatile uint32_t kbd_dfu_step, kbd_dfu_error, kbd_dfu_runs;

static uint8_t dfu_addr, dfu_pending;
static uint8_t buf[PAGE] __attribute__((aligned(4)));

void kbd_dfu_mount(uint8_t daddr)
{
        uint16_t vid = 0, pid = 0;

        tuh_vid_pid_get(daddr, &vid, &pid);
        kbd_dfu_seen[kbd_dfu_seen_n++ % 8u] = (uint32_t)vid << 16 | pid;
        if (vid == 0x0483 && pid == 0xdf11) {
                dfu_addr = daddr;
                dfu_pending = 1;
                kbd_dfu_state = 1;
        }
}

void kbd_dfu_umount(uint8_t daddr)
{
        if (daddr == dfu_addr)
                dfu_pending = 0;
}

static bool req(uint8_t type, uint8_t request, uint16_t value, void *data, uint16_t len)
{
        tusb_control_request_t r = {
                .bmRequestType = type, .bRequest = request, .wValue = value, .wIndex = 0, .wLength = len,
        };
        tuh_xfer_t x = { .daddr = dfu_addr, .ep_addr = 0, .setup = &r, .buffer = data, .complete_cb = NULL };

        return tuh_control_xfer(&x) && x.result == XFER_RESULT_SUCCESS;
}

static int status(void)                 /* waits out dfuDNBUSY; returns bState, or -1 */
{
        uint8_t s[6];

        for (int i = 0; i < 200; i++) {
                if (!req(0xa1, DFU_GETSTATUS, 0, s, 6))
                        return -1;
                if (s[0]) {
                        kbd_dfu_error = 0x100u | s[0];
                        return -1;
                }
                if (s[4] != 4)          /* dfuDNBUSY */
                        return s[4];
                uint32_t ms = s[1] | s[2] << 8 | (uint32_t)s[3] << 16;      /* bwPollTimeout */
                sleep_ms(ms ? (ms > 100u ? 100u : ms) : 1u);
        }
        return -1;
}

static bool command(uint8_t cmd, uint32_t addr)  /* DfuSe 0x21 set address, 0x41 erase page */
{
        uint8_t c[5] = { cmd, (uint8_t)addr, (uint8_t)(addr >> 8), (uint8_t)(addr >> 16), (uint8_t)(addr >> 24) };

        if (!req(0x21, DFU_DNLOAD, 0, c, 5))
                return false;
        return status() == 5;           /* dfuDNLOAD_IDLE */
}

static bool idle(void)
{
        uint8_t s[6];

        if (!req(0xa1, DFU_GETSTATUS, 0, s, 6))
                return false;
        if (s[4] == 10)                 /* dfuERROR */
                req(0x21, DFU_CLRSTATUS, 0, NULL, 0);
        return req(0x21, DFU_ABORT, 0, NULL, 0);
}

static bool load(void)
{
        const uint32_t n = sizeof kbd_fw, pages = (n + PAGE - 1u) / PAGE;

        kbd_dfu_error = 0;
        if (!idle()) { kbd_dfu_error = 1; return false; }
        kbd_dfu_state = 2;
        for (uint32_t p = 0; p < pages; p++) {
                kbd_dfu_step = p;
                if (!command(0x41, ST_FLASH + p * PAGE)) { kbd_dfu_error |= 0x2000u | p; return false; }
        }
        kbd_dfu_state = 3;
        for (uint32_t p = 0; p < pages; p++) {
                uint32_t k = n - p * PAGE < PAGE ? n - p * PAGE : PAGE;
                kbd_dfu_step = p;
                memset(buf, 0xff, PAGE);
                memcpy(buf, kbd_fw + p * PAGE, k);
                if (!command(0x21, ST_FLASH + p * PAGE) || !req(0x21, DFU_DNLOAD, 2, buf, (uint16_t)((k + 3u) & ~3u)) || status() != 5) {
                        kbd_dfu_error |= 0x3000u | p;
                        return false;
                }
        }
        kbd_dfu_state = 4;
        for (uint32_t p = 0; p < pages; p++) {
                uint32_t k = n - p * PAGE < PAGE ? n - p * PAGE : PAGE;
                kbd_dfu_step = p;
                if (!command(0x21, ST_FLASH + p * PAGE) || !req(0x21, DFU_ABORT, 0, NULL, 0) ||
                    !req(0xa1, DFU_UPLOAD, 2, buf, (uint16_t)k) || memcmp(buf, kbd_fw + p * PAGE, k)) {
                        kbd_dfu_error |= 0x4000u | p;
                        return false;
                }
                req(0x21, DFU_ABORT, 0, NULL, 0);
        }
        /* leave: address = start of flash, then an empty download; the bootloader resets into the new firmware */
        if (!command(0x21, ST_FLASH)) { kbd_dfu_error |= 0x5000u; return false; }
        req(0x21, DFU_DNLOAD, 0, NULL, 0);
        uint8_t s[6];
        req(0xa1, DFU_GETSTATUS, 0, s, 6);
        return true;
}

void kbd_dfu_task(void)
{
        if (!dfu_pending)
                return;
        dfu_pending = 0;
        for (int i = 0; i < 3; i++) {   /* a failed load leaves the keyboard in its bootloader: try again */
                kbd_dfu_runs++;
                if (load()) {
                        kbd_dfu_state = 5;
                        return;
                }
                kbd_dfu_state = 9;
                sleep_ms(500);
        }
}
