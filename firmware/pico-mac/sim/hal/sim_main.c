/* Virtual notebook board: process entry. Loads the wiring, starts the device models and the hardware thread,
 * runs the scenario, and calls the firmware's main() (compiled as firmware_main) on core 0.
 *
 *   vboard.exe --out DIR --wiring DIR/wiring.txt [--scenario FILE] [--seconds N] [--no-mouse] [--stdin]
 *
 * Scenario lines: "<seconds> <action> [args]" (# comments). Actions:
 *   uart <text>            send a line to the firmware console (UART0 RX)
 *   mouse <dx> <dy>        USB mouse movement;  button <0|1>;  click
 *   key <hex HID code>     press and release a key on the USB keyboard;  type <text>
 *   snap <name>            save the panel image to frames/<name>.png
 *   lid <0|1>              1 = lid closed (Hall switch pulls LID_N low)
 *   sdcard <0|1>           1 = card inserted (CD switch pulls SD_CD_N low)
 *   headset <0|1>          plug event at the codec (if the codec model supports it)
 *   end                    finish the run
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"
#include "sim_piodma.h"
#include "../models/panel_ls060.h"
#include "../models/codec_aic3100.h"

extern int firmware_main(void);
extern uint64_t umac_get_global_time_us(void);
extern volatile uint32_t video_pause_until_us;  /* src/video_ls060.c boot-quiet LCD gate */
static bool no_video_pause;

/* --no-video-pause: keep the firmware's 35 s boot-quiet LCD gate open so the panel shows the boot as it happens */
static void video_pause_off(void *ctx, uint64_t now_ns)
{
        (void)ctx;
        if (video_pause_until_us) {
                video_pause_until_us = 0;
                sim_log("main", "--no-video-pause: cleared video_pause_until_us at %.3f s", now_ns / 1e9);
        }
}
extern bool sim_usb_mouse_present;

#define MAX_TICKERS 16
static sim_tick_fn tickers[MAX_TICKERS];
static void *ticker_ctx[MAX_TICKERS];
static unsigned ntickers;
static volatile int finishing;
static double run_seconds = 120.0;
static char scenario_path[1024];

void sim_add_ticker(sim_tick_fn fn, void *ctx)
{
        if (ntickers < MAX_TICKERS) {
                ticker_ctx[ntickers] = ctx;
                tickers[ntickers++] = fn;
        }
}

void sim_finish(const char *status)
{
        if (__atomic_exchange_n(&finishing, 1, __ATOMIC_SEQ_CST))
                return;
        fflush(stdout);
        sim_lock();
        panel_ls060_finish();
        codec_aic3100_finish();
        sim_unlock();
        unsigned f = sim_fail_count();
        char st[128];
        snprintf(st, sizeof(st), "%s%s", status, f ? " with failures" : "");
        sim_write_report(st);
        sim_log("main", "finished: %s (%u failure kinds)", st, f);
        fprintf(stderr, "[sim] finished: %s, %u failure kinds, report in %s/report.json\n", st, f, sim_out_dir());
        fflush(stderr);
        ExitProcess(f ? 1 : 0);
}

static DWORD WINAPI hw_thread(LPVOID arg)
{
        (void)arg;
        sim_set_thread_core(-1);
        uint64_t last_tick = 0;
        while (!finishing) {
                uint64_t now = sim_now_ns();
                sim_lock();
                sim_gpio_sync_regs();
                sim_pio_run_until(now);
                sim_dma_service(now);
                if (now - last_tick >= 20000u) {
                        last_tick = now;
                        for (unsigned i = 0; i < ntickers; i++)
                                tickers[i](ticker_ctx[i], now);
                }
                sim_unlock();
                SwitchToThread();
        }
        return 0;
}

/* ---------------------------------------------------------------- scenario */
static const struct { char c; uint8_t code; bool shift; } keymap[] = {
        {' ', 0x2c, 0}, {'\n', 0x28, 0}, {'.', 0x37, 0}, {',', 0x36, 0}, {'-', 0x2d, 0}, {'/', 0x38, 0},
        {':', 0x33, 1}, {';', 0x33, 0}, {'!', 0x1e, 1}, {'?', 0x38, 1},
};

static void type_char(char c)
{
        uint8_t keys[6] = { 0 }, mod = 0, code = 0;
        if (isalpha((unsigned char)c)) {
                code = (uint8_t)(0x04 + (tolower((unsigned char)c) - 'a'));
                mod = isupper((unsigned char)c) ? 0x02 : 0;
        } else if (c >= '1' && c <= '9') {
                code = (uint8_t)(0x1e + (c - '1'));
        } else if (c == '0') {
                code = 0x27;
        } else {
                for (unsigned i = 0; i < sizeof(keymap) / sizeof(keymap[0]); i++)
                        if (keymap[i].c == c) {
                                code = keymap[i].code;
                                mod = keymap[i].shift ? 0x02 : 0;
                        }
        }
        if (!code)
                return;
        keys[0] = code;
        sim_usb_inject_key(mod, keys);
        Sleep(40);
        memset(keys, 0, sizeof(keys));
        sim_usb_inject_key(0, keys);
        Sleep(40);
}

static void drive_net(const char *net, int level, const char *what)
{
        int g = sim_wiring_gpio_by_net(net);
        if (g < 0) {
                sim_fail("scenario", "%s: no GPIO on net %s in the netlist", what, net);
                return;
        }
        sim_pin_drive(g, level);
        sim_log("scenario", "%s: GPIO%d (%s) %s", what, g, net, level < 0 ? "released" : level ? "driven high" : "pulled low");
}

static void run_action(const char *act, const char *args)
{
        sim_log("scenario", "%s %s", act, args);
        if (!strcmp(act, "uart")) {
                char line[512];
                snprintf(line, sizeof(line), "%s\n", args);
                sim_uart_rx_push(line);
        } else if (!strcmp(act, "mouse")) {
                int dx = 0, dy = 0;
                sscanf(args, "%d %d", &dx, &dy);
                sim_usb_inject_mouse(dx, dy, -1);
        } else if (!strcmp(act, "button")) {
                sim_usb_inject_mouse(0, 0, atoi(args) ? 1 : 0);
        } else if (!strcmp(act, "click")) {
                sim_usb_inject_mouse(0, 0, 1);
                Sleep(120);
                sim_usb_inject_mouse(0, 0, 0);
        } else if (!strcmp(act, "key")) {
                uint8_t keys[6] = { (uint8_t)strtol(args, NULL, 16) };
                sim_usb_inject_key(0, keys);
                Sleep(60);
                memset(keys, 0, sizeof(keys));
                sim_usb_inject_key(0, keys);
        } else if (!strcmp(act, "type")) {
                for (const char *p = args; *p; p++)
                        type_char(*p);
        } else if (!strcmp(act, "snap")) {
                panel_ls060_snapshot(args);
                char key[64];
                snprintf(key, sizeof(key), "snap_%s", args);
                sim_note("timing", key, "wall %.3f s, guest %.3f s", sim_now_ns() / 1e9,
                         umac_get_global_time_us() / 1e6);
        } else if (!strcmp(act, "lid")) {
                drive_net("LID_N", atoi(args) ? 0 : -1, "lid");
        } else if (!strcmp(act, "sdcard")) {
                drive_net("SD_CD_N", atoi(args) ? 0 : -1, "sdcard");
        } else if (!strcmp(act, "headset")) {
                codec_aic3100_inject_headset(atoi(args));
        } else if (!strcmp(act, "spkshort")) {
                codec_aic3100_inject_speaker_short(atoi(args));
        } else if (!strcmp(act, "end")) {
                sim_finish("scenario end");
        } else {
                sim_fail("scenario", "unknown action '%s'", act);
        }
}

static DWORD WINAPI scenario_thread(LPVOID arg)
{
        (void)arg;
        FILE *f = scenario_path[0] ? fopen(scenario_path, "r") : NULL;
        if (scenario_path[0] && !f)
                sim_fail("scenario", "cannot open %s", scenario_path);
        char line[600];
        while (f && fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n")] = 0;
                char *p = line;
                while (isspace((unsigned char)*p))
                        p++;
                if (!*p || *p == '#')
                        continue;
                double t = strtod(p, &p);
                while (isspace((unsigned char)*p))
                        p++;
                char act[32] = { 0 };
                int n = 0;
                sscanf(p, "%31s%n", act, &n);
                p += n;
                while (isspace((unsigned char)*p))
                        p++;
                while (sim_now_ns() / 1e9 < t && !finishing)
                        Sleep(5);
                run_action(act, p);
        }
        if (f)
                fclose(f);
        return 0;
}

static DWORD WINAPI stdin_thread(LPVOID arg)
{
        (void)arg;
        char line[512];
        while (fgets(line, sizeof(line), stdin))
                sim_uart_rx_push(line);
        return 0;
}

static DWORD WINAPI timeout_thread(LPVOID arg)
{
        (void)arg;
        while (sim_now_ns() / 1e9 < run_seconds)
                Sleep(100);
        sim_finish("time limit");
        return 0;
}

int main(int argc, char **argv)
{
        const char *out = "sim_out", *wiring = NULL;
        bool want_stdin = false;
        for (int i = 1; i < argc; i++) {
                if (!strcmp(argv[i], "--out") && i + 1 < argc)
                        out = argv[++i];
                else if (!strcmp(argv[i], "--wiring") && i + 1 < argc)
                        wiring = argv[++i];
                else if (!strcmp(argv[i], "--scenario") && i + 1 < argc)
                        snprintf(scenario_path, sizeof(scenario_path), "%s", argv[++i]);
                else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
                        run_seconds = atof(argv[++i]);
                else if (!strcmp(argv[i], "--no-mouse"))
                        sim_usb_mouse_present = false;
                else if (!strcmp(argv[i], "--stdin"))
                        want_stdin = true;
                else if (!strcmp(argv[i], "--no-video-pause"))
                        no_video_pause = true;
        }
        sim_time_init();
        sim_lock_init();
        sim_set_out_dir(out);
        sim_set_thread_core(0);
        char wpath[1100];
        snprintf(wpath, sizeof(wpath), "%s", wiring ? wiring : "wiring.txt");
        if (!wiring)
                snprintf(wpath, sizeof(wpath), "%s/wiring.txt", out);
        sim_wiring_load(wpath);
        sim_gpio_init();
        sim_periph_init();
        sim_usb_init();
        sim_lock();
        panel_ls060_init();
        codec_aic3100_init();
        if (no_video_pause)
                sim_add_ticker(video_pause_off, NULL);
        sim_unlock();
        sim_note("main", "board", "%s", SIM_BOARD_NAME);
        sim_log("main", "virtual board %s up; starting firmware", SIM_BOARD_NAME);
        CreateThread(NULL, 0, hw_thread, NULL, 0, NULL);
        CreateThread(NULL, 0, scenario_thread, NULL, 0, NULL);
        CreateThread(NULL, 0, timeout_thread, NULL, 0, NULL);
        if (want_stdin)
                CreateThread(NULL, 0, stdin_thread, NULL, 0, NULL);
        int rc = firmware_main();
        sim_fail("main", "firmware main() returned %d", rc);
        sim_finish("firmware returned");
        return 1;
}
