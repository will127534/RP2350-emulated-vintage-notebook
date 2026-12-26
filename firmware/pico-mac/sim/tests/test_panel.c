/*
 * Stand-alone test for sim/models/panel_ls060.c with stub implementations of the sim.h functions it uses.
 *
 * Fake wiring: WR 21, D00..D07 23..30, CSB 19, RS 20, RESETB 18, ACK 33, OVSYNC 41, VDDL_EN 42, BUSSEL tied low,
 * RD tied high, D08..D15 tied low, VDD/VDDIO high, GND low, N.C. pins not connected.
 *
 * The test drives the command sequence of lcd_init_panel() (src/video_ls060.c), one frame the way
 * lcd_write_full_frame_dma() sends it (LDIMG via SIO, 60000 bytes at the PIO cadence of 4 cycles at 40 MHz =
 * 100 ns, then DISP via SIO) and one frame the way lcd_write_full_frame_sio() + lcd_transfer_display_fast() send
 * it, then reads the PNGs back and checks orientation / polarity, ACK and OVSYNC timing, and a few negative cases.
 *
 * usage: test_panel.exe <out_dir>
 */
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir((p), 0777)
#endif

#include "sim.h"
#include "panel_ls060.h"

#define US 1000ull
#define MS 1000000ull

enum { G_RESET = 18, G_CS = 19, G_RS = 20, G_WR = 21, G_D0 = 23, G_ACK = 33, G_OVSYNC = 41, G_VDDL_EN = 42 };

/* ------------------------------------------------------------------ stubs */
static uint64_t now_ns;
static const char *out_dir = "out_panel";
static FILE *logf;

static int mcu_oe[SIM_NUM_GPIO], mcu_val[SIM_NUM_GPIO], dev_val[SIM_NUM_GPIO];

#define MAXW 64
static struct { int gpio; sim_pin_cb cb; void *ctx; } watches[MAXW];
static int nwatch;
static sim_tick_fn tick_fn;
static void *tick_ctx;
static uint64_t next_tick = 20 * US;

#define MAXF 256
static char fails[MAXF][700];
static int nfail;

/* recorded device output edges */
#define MAXE 4096
static struct { int gpio, level; uint64_t t; } edges[MAXE];
static int nedge;

uint64_t sim_now_ns(void) { return now_ns; }
void sim_sleep_ns(uint64_t ns) { now_ns += ns; }
void sim_lock(void) {}
void sim_unlock(void) {}
int sim_core_num(void) { return -1; }
void sim_irq_raise(unsigned irq) { (void)irq; }
const char *sim_out_dir(void) { return out_dir; }

void sim_log(const char *component, const char *fmt, ...)
{
        va_list ap;
        if (!logf)
                return;
        fprintf(logf, "[%12.6f ms] %s: ", (double)now_ns / 1e6, component);
        va_start(ap, fmt);
        vfprintf(logf, fmt, ap);
        va_end(ap);
        fputc('\n', logf);
}

void sim_fail(const char *component, const char *fmt, ...)
{
        va_list ap;
        char buf[600];
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (nfail < MAXF)
                snprintf(fails[nfail++], sizeof(fails[0]), "%s", buf);
        printf("  [sim_fail %s] %s\n", component, buf);
}

void sim_note(const char *component, const char *key, const char *fmt, ...)
{
        va_list ap;
        printf("  [note %s] %s = ", component, key);
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
        printf("\n");
}

int sim_pin_level(int g)
{
        if (mcu_oe[g])
                return mcu_val[g];
        if (dev_val[g] >= 0)
                return dev_val[g];
        return 0;
}

static void fire(int g, int lvl)
{
        for (int i = 0; i < nwatch; i++)
                if (watches[i].gpio == g)
                        watches[i].cb(watches[i].ctx, g, lvl, now_ns);
}

void sim_pin_drive(int g, int level)
{
        int old = sim_pin_level(g), nw;
        dev_val[g] = level;
        nw = sim_pin_level(g);
        if (old != nw || nedge == 0) {
                if (nedge < MAXE) {
                        edges[nedge].gpio = g;
                        edges[nedge].level = level;
                        edges[nedge].t = now_ns;
                        nedge++;
                }
                if (old != nw)
                        fire(g, nw);
        }
}

void sim_pin_watch(int g, sim_pin_cb cb, void *ctx)
{
        if (nwatch < MAXW) {
                watches[nwatch].gpio = g;
                watches[nwatch].cb = cb;
                watches[nwatch].ctx = ctx;
                nwatch++;
        }
}

void sim_add_ticker(sim_tick_fn fn, void *ctx)
{
        tick_fn = fn;
        tick_ctx = ctx;
}

static const struct { const char *name; int w; } wiring[] = {
        { "WR", G_WR }, { "CSB", G_CS }, { "RS", G_RS }, { "RESETB", G_RESET }, { "ACK", G_ACK },
        { "OVSYNC", G_OVSYNC }, { "VDDL_EN", G_VDDL_EN },
        { "D00", 23 }, { "D01", 24 }, { "D02", 25 }, { "D03", 26 }, { "D04", 27 }, { "D05", 28 }, { "D06", 29 },
        { "D07", 30 },
        { "D08", SIM_WIRE_LOW }, { "D09", SIM_WIRE_LOW }, { "D10", SIM_WIRE_LOW }, { "D11", SIM_WIRE_LOW },
        { "D12", SIM_WIRE_LOW }, { "D13", SIM_WIRE_LOW }, { "D14", SIM_WIRE_LOW }, { "D15", SIM_WIRE_LOW },
        { "BUSSEL", SIM_WIRE_LOW }, { "RD", SIM_WIRE_HIGH },
        { "VDD", SIM_WIRE_HIGH }, { "VDDIO", SIM_WIRE_HIGH }, { "GND", SIM_WIRE_LOW },
};

int sim_wire(const char *device, const char *fn)
{
        if (strcmp(device, "panel"))
                return SIM_WIRE_NC;
        for (size_t i = 0; i < sizeof(wiring) / sizeof(wiring[0]); i++)
                if (!strcmp(wiring[i].name, fn))
                        return wiring[i].w;
        return SIM_WIRE_NC;
}

const char *sim_wire_net(const char *device, const char *fn)
{
        (void)device; (void)fn;
        return "";
}

/* ------------------------------------------------------------------ test bench */
static int checks, check_fails;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { check_fails++; printf("CHECK FAILED %s:%d: ", __FILE__, \
        __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void run_to(uint64_t t)
{
        while (next_tick <= t) {
                now_ns = next_tick;
                if (tick_fn)
                        tick_fn(tick_ctx, now_ns);
                next_tick += 20 * US;
        }
        if (t > now_ns)
                now_ns = t;
}

static void step(uint64_t dt) { run_to(now_ns + dt); }

static uint64_t t_last_wr_rise;

static void mcu(int g, int v)
{
        int old = sim_pin_level(g), nw;
        mcu_oe[g] = 1;
        mcu_val[g] = v;
        nw = sim_pin_level(g);
        if (g == G_WR && v)
                t_last_wr_rise = now_ns;
        if (old != nw)
                fire(g, nw);
}

static void set_bus(uint8_t v)
{
        for (int i = 0; i < 8; i++)
                mcu(G_D0 + i, (v >> i) & 1);
}

/* lcd_write_host_value(): WR low, data, nops, WR high. Host-timed: 1 us per step (not a burst). */
#define SIO_STEP (1 * US)
static void sio_value(uint8_t v)
{
        mcu(G_WR, 0);
        step(SIO_STEP);
        set_bus(v);
        step(SIO_STEP);
        mcu(G_WR, 1);
        step(SIO_STEP);
}

static void start_command(uint8_t c)
{
        mcu(G_CS, 0);
        mcu(G_RS, 0);
        step(SIO_STEP);
        sio_value(c);
        mcu(G_RS, 1);
        step(SIO_STEP);
}

static void finish_command(void)
{
        mcu(G_CS, 1);
        step(SIO_STEP);
}

static void write_params(uint8_t c, const uint8_t *p, int n)
{
        start_command(c);
        for (int i = 0; i < n; i++)
                sio_value(p[i]);
        finish_command();
}

static void write_u8(uint8_t c, uint8_t v) { write_params(c, &v, 1); }

/* PIO program: "out pins, 8 side 0 [1]" / "nop side 1 [1]" at 40 MHz: data + WR low at t, WR high at t+50 ns. */
static void pio_burst(const uint8_t *buf, size_t n)
{
        for (size_t i = 0; i < n; i++) {
                set_bus(buf[i]);
                mcu(G_WR, 0);
                run_to(now_ns + 50);
                mcu(G_WR, 1);
                run_to(now_ns + 50);
        }
}

/* ------------------------------------------------------------------ patterns (host frame 800 x 600, 1 = white) */
static int pattern(int id, int lx, int ly)
{
        if (id == 1)
                return !((lx < 160 && ly < 40) || lx == 700 ||
                         (lx >= 720 && ly >= 560 && (((lx / 8) + (ly / 8)) & 1)));
        return !((lx < 160 && ly >= 560) || ly == 300 || (lx >= 400 && lx < 408));
}

static void make_frame(int id, uint8_t *buf)
{
        for (int ly = 0; ly < 600; ly++)
                for (int bx = 0; bx < 100; bx++) {
                        uint8_t b = 0;
                        for (int i = 0; i < 8; i++)
                                b = (uint8_t)((b << 1) | pattern(id, bx * 8 + i, ly));
                        buf[ly * 100 + bx] = b;
                }
}

/* ------------------------------------------------------------------ PNG reader (8-bit grey, filter 0) */
static uint8_t *read_png(const char *path, int *w, int *h)
{
        FILE *f = fopen(path, "rb");
        uint8_t *file, *idat = NULL, *raw, *img;
        long len;
        size_t ilen = 0, pos = 8;
        uLongf rlen;

        if (!f)
                return NULL;
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        file = malloc((size_t)len);
        if (fread(file, 1, (size_t)len, f) != (size_t)len) {
                fclose(f);
                free(file);
                return NULL;
        }
        fclose(f);
        *w = *h = 0;
        while (pos + 12 <= (size_t)len) {
                uint32_t cl = (uint32_t)file[pos] << 24 | file[pos + 1] << 16 | file[pos + 2] << 8 | file[pos + 3];
                const uint8_t *type = file + pos + 4, *d = file + pos + 8;
                uint32_t crc = (uint32_t)crc32(crc32(0L, type, 4), d, cl);
                uint32_t fcrc = (uint32_t)d[cl] << 24 | d[cl + 1] << 16 | d[cl + 2] << 8 | d[cl + 3];
                if (crc != fcrc) {
                        printf("bad CRC in %s\n", path);
                        free(file);
                        free(idat);
                        return NULL;
                }
                if (!memcmp(type, "IHDR", 4)) {
                        *w = d[0] << 24 | d[1] << 16 | d[2] << 8 | d[3];
                        *h = d[4] << 24 | d[5] << 16 | d[6] << 8 | d[7];
                } else if (!memcmp(type, "IDAT", 4)) {
                        idat = realloc(idat, ilen + cl);
                        memcpy(idat + ilen, d, cl);
                        ilen += cl;
                }
                pos += 12 + cl;
        }
        free(file);
        rlen = (uLongf)(*w + 1) * (uLongf)*h;
        raw = malloc(rlen);
        if (uncompress(raw, &rlen, idat, (uLong)ilen) != Z_OK) {
                free(raw);
                free(idat);
                return NULL;
        }
        free(idat);
        img = malloc((size_t)*w * (size_t)*h);
        for (int y = 0; y < *h; y++)
                memcpy(img + (size_t)y * *w, raw + (size_t)y * (*w + 1) + 1, (size_t)*w);
        free(raw);
        return img;
}

static int find_frame(unsigned n, char *path, size_t sz)
{
        char dir[600], pre[32];
        DIR *d;
        struct dirent *e;
        int found = 0;

        snprintf(dir, sizeof(dir), "%s/frames", out_dir);
        snprintf(pre, sizeof(pre), "frame_%04u_", n);
        d = opendir(dir);
        if (!d)
                return 0;
        while ((e = readdir(d)))
                if (!strncmp(e->d_name, pre, strlen(pre))) {
                        snprintf(path, sz, "%.400s/%.300s", dir, e->d_name);
                        found = 1;
                }
        closedir(d);
        return found;
}

/* Expected physical image under the model's documented DISPDIR=1 mapping (90 degrees clockwise):
 * physical (px, py) shows host pixel (lx = py, ly = 599 - px). 1 = white -> 255. */
static int check_phys(const char *path, int id)
{
        int w, h, bad = 0;
        uint8_t *img = read_png(path, &w, &h);

        if (!img) {
                CHECK(0, "cannot read %s", path);
                return 0;
        }
        CHECK(w == 600 && h == 800, "%s is %dx%d, want 600x800", path, w, h);
        for (int py = 0; py < 800 && w == 600; py++)
                for (int px = 0; px < 600; px++) {
                        int want = pattern(id, py, 599 - px) ? 255 : 0;
                        if (img[py * 600 + px] != want && bad++ < 3)
                                printf("  %s pixel (%d,%d) = %d, want %d\n", path, px, py, img[py * 600 + px], want);
                }
        CHECK(bad == 0, "%s: %d pixels differ from pattern %d", path, bad, id);
        free(img);
        return bad == 0;
}

static int check_host(const char *path, int id)
{
        int w, h, bad = 0;
        uint8_t *img = read_png(path, &w, &h);

        if (!img) {
                CHECK(0, "cannot read %s", path);
                return 0;
        }
        CHECK(w == 800 && h == 600, "%s is %dx%d, want 800x600", path, w, h);
        for (int ly = 0; ly < 600 && w == 800; ly++)
                for (int lx = 0; lx < 800; lx++)
                        if (img[ly * 800 + lx] != (pattern(id, lx, ly) ? 255 : 0))
                                bad++;
        CHECK(bad == 0, "%s: %d pixels differ from host pattern %d", path, bad, id);
        free(img);
        return bad == 0;
}

static int count_fails(const char *kind)
{
        int n = 0;
        for (int i = 0; i < nfail; i++)
                if (!strncmp(fails[i], kind, strlen(kind)))
                        n++;
        return n;
}

/* Probe ACK with CSB low until it goes high; returns the time it rose (0 on timeout). */
static uint64_t wait_ack_high(uint64_t timeout)
{
        uint64_t end = now_ns + timeout;
        mcu(G_CS, 0);
        while (now_ns < end) {
                if (sim_pin_level(G_ACK)) {
                        uint64_t t = now_ns;
                        mcu(G_CS, 1);
                        return t;
                }
                step(20 * US);
        }
        mcu(G_CS, 1);
        return 0;
}

static uint64_t next_ovs_rise_after(uint64_t t)
{
        for (int i = 0; i < nedge; i++)
                if (edges[i].gpio == G_OVSYNC && edges[i].level == 1 && edges[i].t >= t)
                        return edges[i].t;
        return 0;
}

static double absd(double x) { return x < 0 ? -x : x; }

int main(int argc, char **argv)
{
        static uint8_t f1[60000], f2[60000];
        char path[800];
        uint64_t t_normal, t_disp1, t_disp2, ovs1, ack_up;
        int ovs_rises = 0;
        double first_rise = 0, last_rise = 0, min_w = 1e18, max_w = 0;

        if (argc > 1)
                out_dir = argv[1];
        MKDIR(out_dir);
        snprintf(path, sizeof(path), "%s/sim.log", out_dir);
        logf = fopen(path, "w");
        for (int i = 0; i < SIM_NUM_GPIO; i++)
                dev_val[i] = -1;

        printf("== init\n");
        panel_ls060_init();
        CHECK(nfail == 0, "wiring failures at init: %d", nfail);
        CHECK(sim_pin_level(G_ACK) == 1, "ACK must be H while RESETB is low (p.14)");
        CHECK(sim_pin_level(G_OVSYNC) == 0, "OVSYNC must be low before NORMAL");

        /* lcd_gpio_init(): pins become outputs (low), then CS=1 RS=0 WR=1 RESET=0 VDDL_EN=0 */
        step(1 * MS);
        mcu(G_RESET, 0); mcu(G_CS, 0); mcu(G_RS, 0); mcu(G_WR, 0);
        set_bus(0);
        mcu(G_VDDL_EN, 0);
        mcu(G_CS, 1); mcu(G_RS, 0); mcu(G_WR, 1); mcu(G_RESET, 0); mcu(G_VDDL_EN, 0);
        /* lcd_init_panel() */
        mcu(G_VDDL_EN, 1);
        step(10 * MS);
        mcu(G_RESET, 0);
        step(100 * MS);
        mcu(G_RESET, 1);
        step(1 * US);
        CHECK(sim_pin_level(G_ACK) == 0, "ACK must be L with RESETB=H, CSB=H (p.14 table)");
        mcu(G_CS, 0);
        step(1 * US);
        CHECK(sim_pin_level(G_ACK) == 1, "ACK must be H with CSB=L and no transfer (WAIT)");
        mcu(G_CS, 1);
        step(100 * MS);
        write_u8(0x68, 0x00);
        write_params(0x02, NULL, 0);
        t_normal = t_last_wr_rise;
        step(10 * MS);
        write_u8(0x28, 0x01);   /* DISPDIR 90 */
        write_u8(0x2c, 0x00);   /* PRTCLSEL 1 bpp */
        write_u8(0x2b, 0x00);   /* DITHER off */
        write_u8(0x2d, 0x00);   /* MOVIE off */
        write_u8(0x2e, 0x00);   /* FLOAD off */
        /* lcd_pio_dma_init(): pins_to_sio sets WR high / bus 0 */
        set_bus(0);
        write_u8(0x2d, 0x00);
        write_u8(0x2e, 0x00);
        CHECK(nfail == 0, "failures during init sequence: %d", nfail);

        /* ---- frame 1 the lcd_write_full_frame_dma() way */
        printf("== frame 1 (DMA path, 100 ns PIO cadence)\n");
        make_frame(1, f1);
        step(70 * MS);          /* past the end of the power-on sequence */
        start_command(0x20);    /* LDIMG */
        set_bus(0);             /* pins to PIO; PIO drives its own values */
        pio_burst(f1, sizeof(f1));
        step(1 * US);
        set_bus(0x20);          /* lcd_pins_to_sio(): data pins back on SIO (last SIO value: the LDIMG byte) */
        set_bus(0);
        finish_command();
        start_command(0x33);    /* DISP (lcd_transfer_display_fast) */
        t_disp1 = t_last_wr_rise;
        finish_command();
        CHECK(sim_pin_level(G_ACK) == 0, "ACK L with CSB high");
        CHECK(count_fails("pio_timing") > 0, "the 100 ns PIO write cycle must be flagged (tCYCW min 250 ns)");
        mcu(G_CS, 0);
        step(1 * US);
        CHECK(sim_pin_level(G_ACK) == 0, "ACK must be L (ACTIVE) after DISP with CSB low");
        mcu(G_CS, 1);
        ack_up = wait_ack_high(200 * MS);
        ovs1 = next_ovs_rise_after(t_disp1);
        CHECK(ovs1 > 0, "OVSYNC after DISP");
        CHECK(ack_up && absd((double)ack_up - (double)(ovs1 + 30 * MS)) <= 25e3,
              "ACK active until 30 ms after the first OVSYNC following DISP: ACK up at %.3f ms, OVSYNC %.3f ms",
              (double)ack_up / 1e6, (double)ovs1 / 1e6);
        printf("   DISP at %.3f ms, transfer from OVSYNC %.3f ms, ACK back H at %.3f ms (busy %.3f ms)\n",
               (double)t_disp1 / 1e6, (double)ovs1 / 1e6, (double)ack_up / 1e6, (double)(ack_up - t_disp1) / 1e6);
        step(1 * MS);
        CHECK(find_frame(1, path, sizeof(path)), "frame_0001 PNG saved");
        if (find_frame(1, path, sizeof(path)))
                check_phys(path, 1);

        /* ---- frame 2 the lcd_write_full_frame_sio() way */
        printf("== frame 2 (SIO path)\n");
        make_frame(2, f2);
        start_command(0x20);
        for (size_t i = 0; i < sizeof(f2); i += 2) {    /* lcd_write_pixel_word: high byte first */
                sio_value(f2[i]);
                sio_value(f2[i + 1]);
        }
        finish_command();
        start_command(0x33);
        t_disp2 = t_last_wr_rise;
        finish_command();
        ack_up = wait_ack_high(200 * MS);
        CHECK(ack_up > t_disp2 && ack_up - t_disp2 <= 64 * MS, "frame 2 transfer finished (%.3f ms)",
              (double)(ack_up - t_disp2) / 1e6);
        CHECK(!find_frame(2, path, sizeof(path)), "frame 2 must wait for the 2 s save interval");
        step(2200 * MS);
        CHECK(find_frame(2, path, sizeof(path)), "frame_0002 PNG saved after the 2 s interval");
        if (find_frame(2, path, sizeof(path)))
                check_phys(path, 2);
        CHECK(!find_frame(3, path, sizeof(path)), "no third PNG for an unchanged image");

        panel_ls060_snapshot("test_snap");
        snprintf(path, sizeof(path), "%s/frames/test_snap.png", out_dir);
        check_host(path, 2);

        /* ---- OVSYNC behaviour */
        for (int i = 0; i < nedge; i++)
                if (edges[i].gpio == G_OVSYNC && edges[i].level == 1) {
                        if (!ovs_rises)
                                first_rise = (double)edges[i].t;
                        last_rise = (double)edges[i].t;
                        ovs_rises++;
                        for (int j = i + 1; j < nedge; j++)
                                if (edges[j].gpio == G_OVSYNC && edges[j].level == 0) {
                                        double wdt = (double)(edges[j].t - edges[i].t);
                                        if (wdt < min_w) min_w = wdt;
                                        if (wdt > max_w) max_w = wdt;
                                        break;
                                }
                }
        printf("== OVSYNC: %d pulses, first %.3f ms after NORMAL, mean period %.4f ms, width %.0f..%.0f us\n",
               ovs_rises, (first_rise - (double)t_normal) / 1e6,
               ovs_rises > 1 ? (last_rise - first_rise) / (ovs_rises - 1) / 1e6 : 0.0, min_w / 1e3, max_w / 1e3);
        CHECK(absd(first_rise - (double)(t_normal + 24 * MS)) <= 25e3, "first OVSYNC 24 ms after NORMAL");
        CHECK(ovs_rises > 10 && absd((last_rise - first_rise) / (ovs_rises - 1) - 33333333.0) < 1e3,
              "OVSYNC period 1/30 s");
        CHECK(min_w >= 80e3 && max_w <= 125e3, "OVSYNC width ~100 us");
        CHECK(count_fails("pio_timing") > 0 && count_fails("pio_timing") == nfail,
              "only the PIO timing failure in the firmware-like sequence (got %d failures)", nfail);

        /* ---- negative cases */
        printf("== negative cases\n");
        {
                int n0 = nfail;
                write_params(0x99, NULL, 0);
                CHECK(count_fails("unknown_command") == 1, "unknown command flagged");
                write_params(0x28, (const uint8_t[]){ 1, 1 }, 2);
                CHECK(count_fails("param_count") == 1, "extra DISPDIR parameter flagged");
                write_params(0x2b, NULL, 0);
                write_u8(0x2d, 0x00);
                CHECK(count_fails("param_count") == 2, "missing DITHER parameter flagged");
                write_u8(0x2c, 0x08);
                CHECK(count_fails("param_value") == 1, "reserved PRTCLSEL bit flagged");
                write_u8(0x2c, 0x05);
                CHECK(count_fails("protocol") == 1, "PRTCLSEL 101 on the 8-bit bus flagged");
                write_u8(0x2c, 0x00);
                mcu(G_RESET, 0);
                step(1 * US);
                mcu(G_RESET, 1);
                step(1 * MS);
                write_params(0x02, NULL, 0);
                CHECK(count_fails("reset_width") == 1, "1 us reset pulse flagged");
                CHECK(count_fails("tON2") == 1, "command 1 ms after reset flagged");
                CHECK(count_fails("cmd68_missing") == 1, "NORMAL without 68h flagged");
                start_command(0x20);
                for (int i = 0; i < 100; i++)
                        sio_value(0xff);
                finish_command();
                write_params(0x33, NULL, 0);
                CHECK(count_fails("ldimg_short") == 1, "100-byte LDIMG flagged");
                write_params(0x33, NULL, 0);
                CHECK(count_fails("command_while_ack_active") == 1, "DISP while a transfer is pending flagged");
                printf("   %d expected failures recorded\n", nfail - n0);
        }

        printf("== finish\n");
        panel_ls060_finish();
        snprintf(path, sizeof(path), "%s/frames/last.png", out_dir);
        check_phys(path, 2);
        snprintf(path, sizeof(path), "%s/frames/last_host_view.png", out_dir);
        check_host(path, 2);

        if (logf)
                fclose(logf);
        printf("\n%d checks, %d failed\n", checks, check_fails);
        return check_fails ? 1 : 0;
}
