/*
 * Virtual board: Sharp LS060S2UD01 memory-in-pixel LCD module (600 x 800, 8/16-bit host bus).
 *
 * Written from the panel specification "LS060S2UD01 LCD Module Product Specification" (Sharp, LCP-1310002,
 * March 2010), not from the firmware. Page references "p.N" are the spec's own page numbers (LCP-1310002-N);
 * the PDF page is N+2.
 *
 *   p.3  Table 2-1, 3: 600(H) x 800(V) pixels, normally white, pixel (1,1) top left with the FPC at the bottom
 *   p.4  Table 4-1: FPC pin list (names used for sim_wire below)
 *   p.5  Table 6-1 note *2: command 68h, parameter 00h required before NORMAL when VDD is 2.7..3.3 V
 *   p.6  Table 7-1: AC timing of the host bus
 *   p.7  Table 7-2: reset timing; section 8 / Table 8-1: power sequence
 *   p.10 section 10.1/10.2: RAM write / panel transfer, CSB / WR / RD / RS functions
 *   p.11 section 10.2.1: write operation, 500 ns rule after DISP / DISPPTL
 *   p.12-14 section 10.3, Table 10-1: BUSSEL + PRTCLSEL data protocols; section 10.4: ACK terminal
 *   p.15-16 section 11: commands and command list
 *
 * Numbers the spec leaves open (see ASSUMED below and the report): the vertical period (MOVIE "about 30 Hz"),
 * the OVSYNC pulse width and polarity, how long a panel transfer takes, the data polarity (which code is white),
 * the direction of the DISPDIR 90/270 degree turns, the lower RAM bits written by 1/2-bit protocols.
 *
 * PNG output is the physical panel as seen from the front in the orientation of the p.3 figure (600 wide,
 * 800 tall, FPC at the bottom). frames/last_host_view.png additionally shows the image turned back into
 * the host's write order for the DISPDIR in force at the end of the run.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#ifdef _WIN32
#include <direct.h>
#define PANEL_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define PANEL_MKDIR(p) mkdir((p), 0777)
#endif

#include "sim.h"
#include "panel_ls060.h"

#define COMP "panel"

/* ------------------------------------------------------------------ geometry (p.3 Table 2-1) */
#define PHYS_W 600
#define PHYS_H 800
#define NPIX   (PHYS_W * PHYS_H)

/* ------------------------------------------------------------------ timing from the spec (ns) */
#define T_RST_MIN_NS     1500ull      /* p.7 Table 7-2 tRST (reset low width) min 1.5 us */
#define T_RST_C_NS        300ull      /* p.7 Table 7-2 T_RST_C (reset cancel time) max 0.3 us */
#define T_ON1_NS       100000ull      /* p.7 Table 8-1 tON1 min 100 us: VDD up -> RESET high */
#define T_ON2_NS      5000000ull      /* p.7 Table 8-1 tON2 typ 5 ms: RESET high -> NORMAL (used as minimum) */
#define T_ON3_FIX_NS 24000000ull      /* p.7 Table 8-1 tON3 typ 24 ms + 1V after NORMAL */
#define T_OFF1_FIX_NS 32000000ull     /* p.7 Table 8-1 tOFF1 typ 32 ms + 1V after STBY, before RESET low */
#define T_DISP_QUIET_NS  500ull       /* p.11: no write within 500 ns after the DISP / DISPPTL write */

/* p.6 Table 7-1 AC timing (write side) */
#define T_AS_NS     50u               /* RS, CSB setup to WR fall */
#define T_AH_NS     10u               /* RS, CSB hold after WR rise */
#define T_CYCW_NS  250u               /* write cycle (normal mode) */
#define T_CPLW_NS   40u               /* WR low width */
#define T_CPHW_NS   40u               /* WR high width */
#define T_DS_NS     30u               /* data setup to WR rise */
#define T_DH_NS     10u               /* data hold after WR rise */
/* High-speed writing mode (FLOAD=1) rows of Table 7-1: 16bit/2bpp(8 px) 250, 8bit/2bpp(4 px) 125,
 * 8bit/4bpp(2 px) 62.5 ns -- i.e. 31.25 ns per pixel per write. Applied as pixels_per_write * 31.25 ns. */

/* ASSUMED (spec gives no number):
 *  - vertical period 1V: MOVIE "continues automatic transfer at about 30Hz" (p.16) and the power figures
 *    "30fps Movie" (p.5) -> 1V = 1/30 s. 1V also appears in tON3 / tOFF1 (p.7).
 *  - OVSYNC: "Vertical synchronizing signal output" (p.4), no level/width given. Modelled as an active-high
 *    pulse of 100 us at the start of every vertical period, free running from NORMAL + 24 ms until the end of
 *    the STBY sequence, low otherwise. A short pulse is the conservative choice for a host that polls it.
 *  - a panel transfer (DISP, DISPPTL, MOVIE frame) starts at the next vertical sync and scans the 800 gate
 *    lines (top to bottom of the p.3 figure) in 30 ms; ACK "ACTIVE" lasts from the DISP write to the end of
 *    that scan (so 30..63 ms). Lines are taken from RAM as the scan reaches them.
 */
#define T_V_NS        33333333ull
#define T_OVS_PW_NS     100000ull
#define T_SCAN_NS     30000000ull

/* ASSUMED: data polarity. The spec only says "Normally White" (p.3) and never says which RAM code is white.
 * Code value is treated as luminance: all ones = white, all zeros = black. Set to 0 to invert. */
#ifndef LS060_ONE_IS_WHITE
#define LS060_ONE_IS_WHITE 1
#endif

/* PIO burst heuristic (task rule): write cycles closer than 1 us are a burst; a burst whose cycle time stays
 * within +-5 ns for >= 64 cycles is taken as PIO-generated (host-timed SIO is never that regular), and only those
 * get hard timing failures. Everything else is reported as counts. */
#define BURST_NS        1000u
#define PIO_RUN_MIN       64u
#define PIO_RUN_TOL_NS     5u

#define SAVE_INTERVAL_NS 2000000000ull

/* ------------------------------------------------------------------ signals (p.4 Table 4-1 names) */
enum {
        S_BUSSEL, S_RESETB, S_CSB, S_RS, S_WR, S_RD,
        S_D00, S_D15 = S_D00 + 15,
        S_ACK, S_OVSYNC, S_VDDL_EN,
        S_COUNT
};
static const char *const sig_name[S_COUNT] = {
        "BUSSEL", "RESETB", "CSB", "RS", "WR", "RD",
        "D00", "D01", "D02", "D03", "D04", "D05", "D06", "D07",
        "D08", "D09", "D10", "D11", "D12", "D13", "D14", "D15",
        "ACK", "OVSYNC", "VDDL_EN",
};

/* ------------------------------------------------------------------ commands (p.15-16, p.5 note *2) */
#define C_NORMAL   0x02
#define C_STBY     0x04
#define C_RDIMG    0x16
#define C_RDIMGPTL 0x18
#define C_LDIMG    0x20
#define C_LDIMGPTL 0x22
#define C_PTLAREA  0x27
#define C_DISPDIR  0x28
#define C_DITHER   0x2B
#define C_PRTCLSEL 0x2C
#define C_MOVIE    0x2D
#define C_FLOAD    0x2E
#define C_DISP     0x33
#define C_DISPPTL  0x35
#define C_VSET68   0x68

typedef struct {
        uint8_t     code;
        const char *name;
        int         nparams;            /* -1 = image data stream */
} cmd_info_t;

static const cmd_info_t cmd_tab[] = {
        { C_NORMAL,   "NORMAL",   0 },
        { C_STBY,     "STBY",     0 },
        { C_RDIMG,    "RDIMG",    0 },
        { C_RDIMGPTL, "RDIMGPTL", 0 },
        { C_LDIMG,    "LDIMG",   -1 },
        { C_LDIMGPTL, "LDIMGPTL",-1 },
        { C_PTLAREA,  "PTLAREA",  8 },
        { C_DISPDIR,  "DISPDIR",  1 },
        { C_DITHER,   "DITHER",   1 },
        { C_PRTCLSEL, "PRTCLSEL", 1 },
        { C_MOVIE,    "MOVIE",    1 },
        { C_FLOAD,    "FLOAD",    1 },
        { C_DISP,     "DISP",     0 },
        { C_DISPPTL,  "DISPPTL",  0 },
        { C_VSET68,   "CMD68h",   1 },   /* p.5 Table 6-1 note *2 ("Command:68h Parameter:00h") */
};
#define NCMD ((int)(sizeof(cmd_tab) / sizeof(cmd_tab[0])))

/* ------------------------------------------------------------------ failure / warning kinds */
enum {
        F_WIRING, F_NO_RESET, F_RESET_WIDTH, F_TON2, F_BUS_IN_RESET, F_VDDL_EN, F_CMD68, F_UNKNOWN_CMD,
        F_PARAM_COUNT, F_PARAM_VALUE, F_DATA_NO_CMD, F_CMD_WHILE_ACTIVE, F_NOT_NORMAL, F_LDIMG_SHORT,
        F_LDIMG_OVERFLOW, F_PROTOCOL, F_UPPER_BUS, F_RD, F_PTLAREA, F_TIMING_PIO, F_TOFF1,
        F_COUNT
};
static const char *const fail_name[F_COUNT] = {
        "wiring", "no_reset_pulse", "reset_width", "tON2", "bus_in_reset", "VDDL_EN", "cmd68_missing",
        "unknown_command", "param_count", "param_value", "data_without_command", "command_while_ack_active",
        "not_normal", "ldimg_short", "ldimg_overflow", "protocol", "D15_D8_not_low", "RD", "ptlarea",
        "pio_timing", "tOFF1",
};
enum {
        W_TON3, W_DISP_500NS, W_WR_CSB_HIGH, W_TORN, W_BURST_TIMING, W_BUSSEL_CHANGE, W_TON1, W_PIN,
        W_NORMAL_AGAIN, W_LDIMG_EMPTY, W_RESET_NO_STBY, W_VDDL_EN_OFF, W_NO_VTIMING,
        W_COUNT
};
static const char *const warn_name[W_COUNT] = {
        "cmd_during_tON3", "write_within_500ns_of_disp", "wr_while_csb_high", "ram_written_before_scanned",
        "burst_timing", "bussel_changed", "tON1", "pin", "normal_repeated", "ldimg_empty",
        "reset_without_stby", "vddl_en_off_while_on", "disp_without_vtiming",
};

/* ------------------------------------------------------------------ state */
enum pwr { PWR_RESET, PWR_STANDBY, PWR_STARTING, PWR_NORMAL, PWR_STOPPING };
static const char *const pwr_name[] = { "RESET", "STANDBY", "STARTING(tON3)", "NORMAL", "STOPPING(tOFF1)" };

typedef struct { uint64_t n, viol; uint64_t min, max; } tstat_t;

static struct {
        /* wiring */
        int     wire[S_COUNT];
        int     gpio[S_COUNT];
        uint8_t lvl[S_COUNT];
        int     ack_drv, ovs_drv;              /* last level driven, -1 none */

        /* power / reset */
        enum pwr pwr;
        bool     reset_seen;
        uint64_t t_reset_fall, t_reset_rise, t_vddl_rise;
        bool     first_write_after_reset;
        bool     cmd68_seen;
        uint64_t t_normal, t_on_done, t_stby, t_off_done;

        /* registers (p.16 command list defaults) */
        uint8_t  dispdir, dither, prtclsel, movie, fload;
        uint8_t  shown_rot;                     /* DISPDIR in force when the shown image was transferred */
        uint16_t ptl_x, ptl_y, ptl_w, ptl_h;

        /* command decoder */
        const cmd_info_t *cur;
        int      nparam;
        uint8_t  params[8];
        uint32_t cmd_count[NCMD];
        uint32_t unknown_cmds;

        /* image load */
        bool     loading, load_partial;
        uint8_t  load_proto, load_rot;
        int      load_ppw;
        uint32_t load_w, load_h, load_x0, load_y0;
        uint32_t load_k, load_total;
        uint64_t load_writes, load_overflow;
        uint32_t ldimg_n, ldimg_complete;
        uint64_t ldimg_wr_last, ldimg_wr_min, ldimg_wr_max;

        /* RAM (4-bit codes, physical layout) and the visible image (8-bit luminance) */
        uint8_t  *ram;
        uint8_t  *vis, *saved;
        uint32_t row_gen[PHYS_H];
        uint32_t write_gen, disp_gen;

        /* vertical timing / transfers */
        bool     vt_running;
        uint64_t next_v;
        bool     ovs_high;
        uint64_t ovs_fall;
        uint64_t ovs_pulses;
        bool     xfer_pending, pending_partial;
        bool     scanning, scan_partial, scan_movie;
        uint64_t scan_start, scan_end;
        int      rows_done;
        uint32_t scan_x0, scan_x1, scan_y0, scan_y1;     /* physical rect of a partial transfer */
        uint32_t torn_rows;
        uint64_t frames, frames_disp, frames_ptl, frames_movie, frames_torn;
        uint64_t t_adv;

        /* PNG saving */
        bool     saved_any, save_dirty;
        uint64_t t_last_save;
        uint32_t png_n;
        char     frames_dir[1024];

        /* bus timing */
        uint64_t t_fall, t_prev_fall, t_rise, t_data, t_ctl;
        bool     have_fall, have_prev_fall, have_rise, dh_pending, last_cycle_burst;
        bool     ctl_after_rise_pending;
        uint64_t run_len, run_ref;
        uint64_t writes, writes_ignored, burst_cycles, pio_cycles;
        tstat_t  st_cyc, st_low, st_high, st_ds, st_dh;
        uint64_t sio_tas_short, sio_tah_short;
        bool     disp_quiet_check;
        uint64_t t_disp;

        uint32_t fail_n[F_COUNT];
        uint32_t warn_n[W_COUNT];
        bool     inited;
} P;

/* ------------------------------------------------------------------ reporting helpers */
static void pfail(int kind, const char *fmt, ...)
{
        char buf[600];
        va_list ap;

        P.fail_n[kind]++;
        if (P.fail_n[kind] > 3) {
                if (P.fail_n[kind] == 4)
                        sim_log(COMP, "FAIL %s: further occurrences only counted", fail_name[kind]);
                return;
        }
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        sim_fail(COMP, "%s: %s", fail_name[kind], buf);
        sim_log(COMP, "FAIL %s: %s", fail_name[kind], buf);
}

static void pwarn(int kind, const char *fmt, ...)
{
        char buf[600];
        va_list ap;

        P.warn_n[kind]++;
        if (P.warn_n[kind] > 3)
                return;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        sim_log(COMP, "WARN %s: %s", warn_name[kind], buf);
}

static void tstat_add(tstat_t *s, uint64_t v, bool viol)
{
        if (!s->n || v < s->min) s->min = v;
        if (!s->n || v > s->max) s->max = v;
        s->n++;
        if (viol) s->viol++;
}

static const cmd_info_t *find_cmd(uint8_t c)
{
        for (int i = 0; i < NCMD; i++)
                if (cmd_tab[i].code == c)
                        return &cmd_tab[i];
        return NULL;
}

/* ------------------------------------------------------------------ PNG (8-bit grey, zlib) */
static void png_be32(uint8_t *p, uint32_t v)
{
        p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void png_chunk(FILE *f, const char *type, const uint8_t *d, uint32_t len)
{
        uint8_t b[4];
        uLong crc = crc32(0L, (const Bytef *)type, 4);

        if (len)
                crc = crc32(crc, d, len);
        png_be32(b, len);
        fwrite(b, 1, 4, f);
        fwrite(type, 1, 4, f);
        if (len)
                fwrite(d, 1, len, f);
        png_be32(b, (uint32_t)crc);
        fwrite(b, 1, 4, f);
}

static bool png_write_grey(const char *path, int w, int h, const uint8_t *pix)
{
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
        size_t raw_len = (size_t)(w + 1) * (size_t)h;
        uint8_t *raw = malloc(raw_len);
        uLongf zlen = compressBound((uLong)raw_len);
        uint8_t *z = malloc(zlen);
        uint8_t ihdr[13];
        FILE *f;
        bool ok = false;

        if (!raw || !z)
                goto out;
        for (int y = 0; y < h; y++) {
                raw[(size_t)y * (w + 1)] = 0;
                memcpy(raw + (size_t)y * (w + 1) + 1, pix + (size_t)y * w, (size_t)w);
        }
        if (compress2(z, &zlen, raw, (uLong)raw_len, 1) != Z_OK)
                goto out;
        f = fopen(path, "wb");
        if (!f)
                goto out;
        fwrite(sig, 1, 8, f);
        png_be32(ihdr, (uint32_t)w);
        png_be32(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 0; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        png_chunk(f, "IHDR", ihdr, 13);
        png_chunk(f, "IDAT", z, (uint32_t)zlen);
        png_chunk(f, "IEND", NULL, 0);
        ok = fclose(f) == 0;
out:
        free(raw);
        free(z);
        return ok;
}

static void save_frame(uint64_t now)
{
        char path[1200];

        P.png_n++;
        snprintf(path, sizeof(path), "%s/frame_%04u_t%010.3fs.png", P.frames_dir, (unsigned)P.png_n,
                 (double)now / 1e9);
        if (!png_write_grey(path, PHYS_W, PHYS_H, P.vis))
                sim_log(COMP, "could not write %s", path);
        else
                sim_log(COMP, "saved %s (frame %llu)", path, (unsigned long long)P.frames);
        memcpy(P.saved, P.vis, NPIX);
        P.saved_any = true;
        P.save_dirty = false;
        P.t_last_save = now;
}

/* ------------------------------------------------------------------ geometry helpers */
/* Logical frame size for a DISPDIR rotation: the host writes 600-wide lines with no turn / 180 degrees, and
 * 800-wide lines with the 90 / 270 degree turns (p.15 DISPDIR). */
static void logical_size(uint8_t rot, uint32_t *w, uint32_t *h)
{
        if (rot & 1) { *w = PHYS_H; *h = PHYS_W; }
        else         { *w = PHYS_W; *h = PHYS_H; }
}

/* Logical (host) pixel -> physical panel pixel (p.3 figure orientation).
 * ASSUMED: the "90 degree turn" turns the host image 90 degrees clockwise on the panel (host top-left lands at
 * the panel's top-right corner, pixel (600,1)); 270 is counter-clockwise. The spec does not give a direction. */
static inline void log_to_phys(uint8_t rot, uint32_t lx, uint32_t ly, uint32_t *px, uint32_t *py)
{
        switch (rot & 3) {
        case 0: *px = lx;               *py = ly;               break;
        case 1: *px = PHYS_W - 1 - ly;  *py = lx;               break;
        case 2: *px = PHYS_W - 1 - lx;  *py = PHYS_H - 1 - ly;  break;
        default:*px = ly;               *py = PHYS_H - 1 - lx;  break;
        }
}

static bool bus16(void)
{
        return P.lvl[S_BUSSEL] != 0;
}

/* Pixels carried by one write for a protocol (Table 10-1); 0 = not valid for this bus width. */
static int proto_ppw(uint8_t proto, bool wide)
{
        switch (proto) {
        case 0: return 8;
        case 1: return 4;
        case 2: return 2;
        case 5: return wide ? 8 : 0;
        case 6: return wide ? 4 : 0;
        default: return 0;
        }
}

static const char *proto_desc(uint8_t proto)
{
        switch (proto) {
        case 0: return "1 bit/pixel";
        case 1: return "2 bit/pixel";
        case 2: return "4 bit/pixel";
        case 5: return "2 bit/pixel (16-bit packed)";
        case 6: return "4 bit/pixel (16-bit packed)";
        default: return "invalid";
        }
}

static bool ptl_check(const char *what, uint8_t rot, int ppw)
{
        uint32_t lw, lh;
        int unit = ppw;

        logical_size(rot, &lw, &lh);
        if (P.fload && unit < 8)
                unit = 8;       /* p.15 PTLAREA note: multiple of 8 in high speed write mode */
        if (!P.ptl_w || !P.ptl_h) {
                pfail(F_PTLAREA, "%s with PTLAREA width %u height %u", what, P.ptl_w, P.ptl_h);
                return false;
        }
        if ((uint32_t)P.ptl_x + P.ptl_w > lw || (uint32_t)P.ptl_y + P.ptl_h > lh) {
                pfail(F_PTLAREA, "%s area x=%u y=%u w=%u h=%u outside the %ux%u frame (DISPDIR %u)", what,
                      P.ptl_x, P.ptl_y, P.ptl_w, P.ptl_h, lw, lh, rot);
                return false;
        }
        if (unit > 0 && ((P.ptl_x % unit) || (P.ptl_w % unit))) {
                pfail(F_PTLAREA, "%s X start %u / width %u not a multiple of %d pixels (p.15 PTLAREA note)", what,
                      P.ptl_x, P.ptl_w, unit);
                return false;
        }
        return true;
}

/* ------------------------------------------------------------------ outputs */
static bool xfer_active(void)
{
        return P.xfer_pending || P.scanning;
}

/* p.14 section 10.4: RESETB=L -> H; RESETB=H, CSB=H -> L; CSB=L -> L while a panel transfer is ACTIVE,
 * H while WAIT.
 * LS060_ACK_HW_OBSERVED (default 1): the table's "CSB=H -> L" row is not what the real
 * panel does. Measured on the eval board (ACK on GPIO39 + 10k pull-up), 2026-04-10:
 * "LCD ACK never went active after DISP: ACK=1" - polled for 80 ms right after DISP with CSB high, i.e. through
 * the whole panel transfer - and "ACK=1" in every movie-mode status line. So with CSB high ACK never reads low,
 * not even while a transfer runs: the model releases ACK (the board's pull-up makes it read high) and drives it
 * per Table 10-4 only while CSB is low. Whether the panel floats ACK or drives it high is not known (a 1 k to GND
 * at the ACK test point would tell). Set it to 0 to model Table 10-4 literally. */
#ifndef LS060_ACK_HW_OBSERVED
#define LS060_ACK_HW_OBSERVED 1
#endif
static void update_ack(void)
{
        int lvl;

        if (P.gpio[S_ACK] < 0)
                return;
        if (!P.lvl[S_RESETB])
                lvl = 1;
#if LS060_ACK_HW_OBSERVED
        else if (P.lvl[S_CSB])
                lvl = -1;       /* not driven: the board's pull-up decides (eval: 10k, notebook: adapter R4 10k) */
#else
        else if (P.lvl[S_CSB])
                lvl = 0;
#endif
        else
                lvl = xfer_active() ? 0 : 1;
        if (lvl != P.ack_drv) {
                P.ack_drv = lvl;
                sim_pin_drive(P.gpio[S_ACK], lvl);
        }
}

static void drive_ovsync(int lvl)
{
        if (P.gpio[S_OVSYNC] >= 0 && lvl != P.ovs_drv) {
                P.ovs_drv = lvl;
                sim_pin_drive(P.gpio[S_OVSYNC], lvl);
        }
}

static inline uint8_t code_to_lum(uint8_t code)
{
        /* DITHER off: "4 gray scale display" from the top two RAM bits; on: 16 levels (p.15 DITHER).
         * The spatial dither pattern itself is not specified; shown as the equivalent grey. */
        uint8_t l = P.dither ? (uint8_t)(code * 17u) : (uint8_t)((code >> 2) * 85u);
        return LS060_ONE_IS_WHITE ? l : (uint8_t)(255u - l);
}

static void scan_rows_to(int target)
{
        if (target > PHYS_H)
                target = PHYS_H;
        for (int py = P.rows_done; py < target; py++) {
                if (P.scan_partial && ((uint32_t)py < P.scan_y0 || (uint32_t)py >= P.scan_y1))
                        continue;
                uint32_t x0 = P.scan_partial ? P.scan_x0 : 0, x1 = P.scan_partial ? P.scan_x1 : PHYS_W;
                const uint8_t *src = P.ram + (size_t)py * PHYS_W;
                uint8_t *dst = P.vis + (size_t)py * PHYS_W;
                for (uint32_t px = x0; px < x1; px++)
                        dst[px] = code_to_lum(src[px]);
                if (!P.scan_movie && P.row_gen[py] > P.disp_gen)
                        P.torn_rows++;
        }
        if (target > P.rows_done)
                P.rows_done = target;
}

static void start_scan(uint64_t t)
{
        P.scanning = true;
        P.scan_movie = !P.xfer_pending;
        P.scan_partial = P.xfer_pending && P.pending_partial;
        P.xfer_pending = false;
        P.scan_start = t;
        P.scan_end = t + T_SCAN_NS;
        P.shown_rot = P.dispdir;
        P.rows_done = 0;
        P.torn_rows = 0;
        if (P.scan_partial) {
                uint32_t ax, ay, bx, by;
                log_to_phys(P.dispdir, P.ptl_x, P.ptl_y, &ax, &ay);
                log_to_phys(P.dispdir, P.ptl_x + P.ptl_w - 1u, P.ptl_y + P.ptl_h - 1u, &bx, &by);
                P.scan_x0 = ax < bx ? ax : bx; P.scan_x1 = (ax < bx ? bx : ax) + 1u;
                P.scan_y0 = ay < by ? ay : by; P.scan_y1 = (ay < by ? by : ay) + 1u;
        }
        update_ack();
}

static void end_scan(uint64_t t)
{
        scan_rows_to(PHYS_H);
        P.scanning = false;
        P.frames++;
        if (P.scan_movie)
                P.frames_movie++;
        else if (P.scan_partial)
                P.frames_ptl++;
        else
                P.frames_disp++;
        if (P.torn_rows) {
                P.frames_torn++;
                pwarn(W_TORN, "transfer ending at %.3f ms showed %u gate lines whose RAM was rewritten after the "
                      "DISP (RAM write during ACK active is allowed by p.14, the image mixes two frames)",
                      (double)t / 1e6, (unsigned)P.torn_rows);
        }
        update_ack();

        if (!P.saved_any) {
                save_frame(t);
        } else if (memcmp(P.vis, P.saved, NPIX) != 0) {
                if (t - P.t_last_save >= SAVE_INTERVAL_NS)
                        save_frame(t);
                else
                        P.save_dirty = true;
        } else {
                P.save_dirty = false;
        }
}

/* Bring the time-driven state (vertical timing, transfers, power sequence) up to `now`. */
static void advance(uint64_t now)
{
        enum { EV_NONE, EV_SCAN_END, EV_OVS_FALL, EV_ON_DONE, EV_OFF_DONE, EV_VSYNC };

        if (now < P.t_adv)
                now = P.t_adv;
        for (int guard = 0; guard < 100000; guard++) {
                uint64_t tn = UINT64_MAX;
                int ev = EV_NONE;

                if (P.scanning && P.scan_end < tn)                    { tn = P.scan_end;   ev = EV_SCAN_END; }
                if (P.ovs_high && P.ovs_fall < tn)                    { tn = P.ovs_fall;   ev = EV_OVS_FALL; }
                if (P.pwr == PWR_STARTING && P.t_on_done < tn)        { tn = P.t_on_done;  ev = EV_ON_DONE; }
                if (P.pwr == PWR_STOPPING && P.t_off_done < tn)       { tn = P.t_off_done; ev = EV_OFF_DONE; }
                if (P.vt_running && P.next_v < tn)                    { tn = P.next_v;     ev = EV_VSYNC; }
                if (ev == EV_NONE || tn > now)
                        break;
                switch (ev) {
                case EV_SCAN_END:
                        end_scan(tn);
                        break;
                case EV_OVS_FALL:
                        P.ovs_high = false;
                        drive_ovsync(0);
                        break;
                case EV_ON_DONE:
                        P.pwr = PWR_NORMAL;
                        sim_log(COMP, "power-on sequence complete at %.3f ms", (double)tn / 1e6);
                        break;
                case EV_OFF_DONE:
                        P.pwr = PWR_STANDBY;
                        P.vt_running = false;
                        P.ovs_high = false;
                        drive_ovsync(0);
                        sim_log(COMP, "power-off sequence complete at %.3f ms, STANDBY", (double)tn / 1e6);
                        break;
                case EV_VSYNC:
                        P.next_v += T_V_NS;
                        P.ovs_pulses++;
                        P.ovs_high = true;
                        P.ovs_fall = tn + T_OVS_PW_NS;
                        drive_ovsync(1);
                        if (!P.scanning && (P.xfer_pending || (P.movie && P.pwr != PWR_STOPPING)))
                                start_scan(tn);
                        break;
                }
        }
        if (P.scanning && now > P.scan_start)
                scan_rows_to((int)(((now - P.scan_start) * PHYS_H) / T_SCAN_NS));
        if (P.save_dirty && now - P.t_last_save >= SAVE_INTERVAL_NS)
                save_frame(now);
        P.t_adv = now;
}

static void ticker(void *ctx, uint64_t now_ns)
{
        (void)ctx;
        advance(now_ns);
}

/* ------------------------------------------------------------------ reset / power */
static void regs_default(void)
{
        /* p.16 command list "Default" column */
        P.dispdir = 0; P.dither = 0; P.prtclsel = 1; P.movie = 0; P.fload = 0;
        P.ptl_x = P.ptl_y = P.ptl_w = P.ptl_h = 0;
}

static void close_current(void);

static void enter_reset(uint64_t t)
{
        if (P.pwr == PWR_STOPPING && t < P.t_off_done)
                pfail(F_TOFF1, "RESETB low %.3f ms after STBY, tOFF1 = 32 ms + 1V = %.3f ms (p.7 Table 8-1)",
                      (double)(t - P.t_stby) / 1e6, (double)(T_OFF1_FIX_NS + T_V_NS) / 1e6);
        else if (P.pwr == PWR_NORMAL || P.pwr == PWR_STARTING)
                pwarn(W_RESET_NO_STBY, "RESETB low at %.3f ms while the panel is on, power-off sequence (STBY) "
                      "skipped (p.7 section 8)", (double)t / 1e6);
        close_current();
        P.pwr = PWR_RESET;
        P.vt_running = false;
        P.ovs_high = false;
        P.xfer_pending = false;
        P.scanning = false;
        P.loading = false;
        P.cur = NULL;
        P.cmd68_seen = false;
        regs_default();
        drive_ovsync(0);
}

/* ------------------------------------------------------------------ image load */
static void load_start(bool partial)
{
        bool wide = bus16();
        uint8_t proto = P.prtclsel;
        int ppw = proto_ppw(proto, wide);

        P.loading = false;
        if (!ppw) {
                pfail(F_PROTOCOL, "%s with PRTCLSEL=%u%u%u not defined for the %s bus (p.12 Table 10-1)",
                      partial ? "LDIMGPTL" : "LDIMG", (proto >> 2) & 1, (proto >> 1) & 1, proto & 1,
                      wide ? "16-bit" : "8-bit");
                return;
        }
        if (partial && !ptl_check("LDIMGPTL", P.dispdir, ppw))
                return;
        P.loading = true;
        P.load_partial = partial;
        P.load_proto = proto;
        P.load_rot = P.dispdir;
        P.load_ppw = ppw;
        if (partial) {
                P.load_x0 = P.ptl_x; P.load_y0 = P.ptl_y; P.load_w = P.ptl_w; P.load_h = P.ptl_h;
        } else {
                P.load_x0 = P.load_y0 = 0;
                logical_size(P.dispdir, &P.load_w, &P.load_h);
        }
        P.load_k = 0;
        P.load_total = P.load_w * P.load_h;
        P.load_writes = 0;
        P.load_overflow = 0;
}

static void load_finish(void)
{
        uint64_t expect;

        if (!P.loading)
                return;
        P.loading = false;
        P.ldimg_n++;
        expect = P.load_total / (uint32_t)P.load_ppw;
        P.ldimg_wr_last = P.load_writes;
        if (P.ldimg_n == 1 || P.load_writes < P.ldimg_wr_min) P.ldimg_wr_min = P.load_writes;
        if (P.ldimg_n == 1 || P.load_writes > P.ldimg_wr_max) P.ldimg_wr_max = P.load_writes;
        if (P.load_writes == 0)
                pwarn(W_LDIMG_EMPTY, "%s with no image data", P.load_partial ? "LDIMGPTL" : "LDIMG");
        else if (P.load_writes < expect)
                pfail(F_LDIMG_SHORT, "%s ended after %llu of %llu writes (%u of %u pixels, %s)",
                      P.load_partial ? "LDIMGPTL" : "LDIMG", (unsigned long long)P.load_writes,
                      (unsigned long long)expect, P.load_k, P.load_total, proto_desc(P.load_proto));
        else if (!P.load_overflow)
                P.ldimg_complete++;
}

static inline void ram_put(uint8_t code)
{
        uint32_t lx, ly, px, py;

        if (P.load_k >= P.load_total) {
                P.load_k++;
                return;
        }
        lx = P.load_x0 + P.load_k % P.load_w;
        ly = P.load_y0 + P.load_k / P.load_w;
        P.load_k++;
        log_to_phys(P.load_rot, lx, ly, &px, &py);
        P.ram[(size_t)py * PHYS_W + px] = code;
        P.row_gen[py] = P.write_gen;
}

/* Data protocols, p.12-14 Table 10-1 (1)..(8). RAM keeps 4 bits per pixel (Data[3:0], p.12 "Virtual location
 * on RAM"). ASSUMED: the 1- and 2-bit protocols, which only define Data[3] / Data[3:2], replicate the value
 * into the lower bits (1 -> 1111, 10 -> 1010). */
static void load_write(uint16_t v)
{
        if (!P.loading)
                return;
        P.load_writes++;
        P.write_gen++;
        if (P.load_k >= P.load_total) {
                P.load_overflow++;
                if (P.load_overflow == 1)
                        pfail(F_LDIMG_OVERFLOW, "%s: write %llu past the end of the %u-pixel area (%s); "
                              "extra data ignored", P.load_partial ? "LDIMGPTL" : "LDIMG",
                              (unsigned long long)P.load_writes, P.load_total, proto_desc(P.load_proto));
                return;
        }
        switch (P.load_proto) {
        case 0:         /* (1)/(4): D7 = first pixel ... D0 = 8th pixel, Data[3] */
                for (int i = 7; i >= 0; i--)
                        ram_put(((v >> i) & 1u) ? 0x0f : 0x00);
                break;
        case 1:         /* (2)/(5): D7:D6 first pixel Data[3:2] ... D1:D0 4th */
                for (int i = 6; i >= 0; i -= 2) {
                        uint8_t b = (uint8_t)((v >> i) & 3u);
                        ram_put((uint8_t)((b << 2) | b));
                }
                break;
        case 2:         /* (3)/(6): D7:D4 first pixel Data[3:0], D3:D0 second */
                ram_put((uint8_t)((v >> 4) & 0x0f));
                ram_put((uint8_t)(v & 0x0f));
                break;
        case 5:         /* (7): D15:D14 first pixel ... D1:D0 8th */
                for (int i = 14; i >= 0; i -= 2) {
                        uint8_t b = (uint8_t)((v >> i) & 3u);
                        ram_put((uint8_t)((b << 2) | b));
                }
                break;
        case 6:         /* (8): D15:D12 first pixel ... D3:D0 4th */
                for (int i = 12; i >= 0; i -= 4)
                        ram_put((uint8_t)((v >> i) & 0x0f));
                break;
        }
}

/* ------------------------------------------------------------------ command decoder */
static void close_current(void)
{
        if (!P.cur)
                return;
        if (P.cur->nparams > 0 && P.nparam != P.cur->nparams)
                pfail(F_PARAM_COUNT, "%s (%02Xh) got %d of %d parameters before the next command",
                      P.cur->name, P.cur->code, P.nparam, P.cur->nparams);
        if (P.cur->nparams < 0)
                load_finish();
        P.cur = NULL;
}

static bool check_reserved(uint8_t v, uint8_t mask, const char *what)
{
        if (v & mask) {
                pfail(F_PARAM_VALUE, "%s parameter %02Xh sets bits that must be L (mask %02Xh, p.16 command list)",
                      what, v, mask);
                return false;
        }
        return true;
}

static void apply_params(void)
{
        const uint8_t *p = P.params;

        switch (P.cur->code) {
        case C_PTLAREA:
                check_reserved(p[1], 0xfc, "PTLAREA XSTARTH");
                check_reserved(p[3], 0xfc, "PTLAREA YSTARTH");
                check_reserved(p[5], 0xfc, "PTLAREA WIDTHH");
                check_reserved(p[7], 0xf8, "PTLAREA HEIGHTH");
                P.ptl_x = (uint16_t)(p[0] | ((p[1] & 3u) << 8));
                P.ptl_y = (uint16_t)(p[2] | ((p[3] & 3u) << 8));
                P.ptl_w = (uint16_t)(p[4] | ((p[5] & 3u) << 8));
                P.ptl_h = (uint16_t)(p[6] | ((p[7] & 7u) << 8));
                break;
        case C_DISPDIR:
                check_reserved(p[0], 0xfc, "DISPDIR");
                P.dispdir = p[0] & 3u;
                break;
        case C_DITHER:
                check_reserved(p[0], 0xfe, "DITHER");
                P.dither = p[0] & 1u;
                break;
        case C_PRTCLSEL:
                check_reserved(p[0], 0xf8, "PRTCLSEL");
                if (!proto_ppw(p[0] & 7u, bus16()))
                        pfail(F_PROTOCOL, "PRTCLSEL=%02Xh is not a protocol of Table 10-1 for the %s bus (p.12)",
                              p[0], bus16() ? "16-bit (BUSSEL=H)" : "8-bit (BUSSEL=L)");
                P.prtclsel = p[0] & 7u;
                break;
        case C_MOVIE:
                check_reserved(p[0], 0xfe, "MOVIE");
                P.movie = p[0] & 1u;
                break;
        case C_FLOAD:
                check_reserved(p[0], 0xfe, "FLOAD");
                P.fload = p[0] & 1u;
                break;
        case C_VSET68:
                if (p[0] != 0x00)
                        pfail(F_PARAM_VALUE, "command 68h parameter %02Xh, the spec only gives 00h (p.5 note *2)",
                              p[0]);
                else
                        P.cmd68_seen = true;
                break;
        }
}


static void do_command(uint8_t c, uint64_t t)
{
        const cmd_info_t *ci;

        close_current();
        ci = find_cmd(c);
        if (!ci) {
                P.unknown_cmds++;
                pfail(F_UNKNOWN_CMD, "command %02Xh at %.3f ms is not in the command list (p.16)", c,
                      (double)t / 1e6);
                return;
        }
        P.cmd_count[ci - cmd_tab]++;
        if (xfer_active() && c != C_LDIMG && c != C_LDIMGPTL)
                pfail(F_CMD_WHILE_ACTIVE, "%s (%02Xh) at %.3f ms while a panel transfer is ACTIVE (ACK L): only "
                      "RAM write commands may be input then (p.14 section 10.4)", ci->name, c, (double)t / 1e6);
        if (P.pwr == PWR_STARTING && t < P.t_on_done)
                pwarn(W_TON3, "%s at %.3f ms, %.3f ms after NORMAL, inside tON3 = 24 ms + 1V (p.7 Table 8-1)",
                      ci->name, (double)t / 1e6, (double)(t - P.t_normal) / 1e6);
        P.cur = ci;
        P.nparam = 0;

        switch (c) {
        case C_NORMAL:
                if (P.pwr != PWR_STANDBY) {
                        pwarn(W_NORMAL_AGAIN, "NORMAL at %.3f ms in state %s ignored", (double)t / 1e6,
                              pwr_name[P.pwr]);
                        break;
                }
                if (P.gpio[S_VDDL_EN] >= 0 && !P.lvl[S_VDDL_EN])
                        pfail(F_VDDL_EN, "NORMAL at %.3f ms with VDDL_EN low (power supply generation circuit "
                              "disabled, p.4 Table 4-1)", (double)t / 1e6);
                if (!P.cmd68_seen)
                        pfail(F_CMD68, "NORMAL at %.3f ms without command 68h / parameter 00h since reset; required "
                              "before NORMAL at VDD 2.7..3.3 V (p.5 Table 6-1 note *2)", (double)t / 1e6);
                P.pwr = PWR_STARTING;
                P.t_normal = t;
                P.vt_running = true;
                P.next_v = t + T_ON3_FIX_NS;
                P.t_on_done = t + T_ON3_FIX_NS + T_V_NS;
                sim_log(COMP, "NORMAL at %.3f ms: power-on sequence, first OVSYNC at %.3f ms", (double)t / 1e6,
                        (double)P.next_v / 1e6);
                break;
        case C_STBY:
                if (P.pwr == PWR_NORMAL || P.pwr == PWR_STARTING) {
                        P.pwr = PWR_STOPPING;
                        P.t_stby = t;
                        P.t_off_done = t + T_OFF1_FIX_NS + T_V_NS;
                }
                break;
        case C_RDIMG:
        case C_RDIMGPTL:
                pfail(F_RD, "%s at %.3f ms: RAM read is not modelled%s", ci->name, (double)t / 1e6,
                      P.wire[S_RD] == SIM_WIRE_HIGH ? " and RD is tied high, so the host cannot read anyway" : "");
                break;
        case C_LDIMG:
                load_start(false);
                break;
        case C_LDIMGPTL:
                load_start(true);
                break;
        case C_DISP:
        case C_DISPPTL:
                if (P.pwr != PWR_NORMAL && P.pwr != PWR_STARTING) {
                        pfail(F_NOT_NORMAL, "%s at %.3f ms with the panel in %s (NORMAL not executed)", ci->name,
                              (double)t / 1e6, pwr_name[P.pwr]);
                        break;
                }
                if (c == C_DISPPTL && !ptl_check("DISPPTL", P.dispdir, proto_ppw(P.prtclsel, bus16())))
                        break;
                P.xfer_pending = true;
                P.pending_partial = (c == C_DISPPTL);
                P.disp_gen = P.write_gen;
                P.t_disp = t;
                P.disp_quiet_check = true;
                update_ack();
                break;
        default:
                break;
        }
}

static void do_data(uint16_t v, uint64_t t)
{
        if (!P.cur) {
                pfail(F_DATA_NO_CMD, "data %04Xh at %.3f ms with no command in force", v, (double)t / 1e6);
                return;
        }
        if (P.cur->nparams < 0) {
                load_write(v);
                return;
        }
        if (P.cur->nparams == 0) {
                pfail(F_DATA_NO_CMD, "data %04Xh at %.3f ms after %s, which takes no parameters", v,
                      (double)t / 1e6, P.cur->name);
                return;
        }
        if (P.nparam >= P.cur->nparams) {
                pfail(F_PARAM_COUNT, "extra parameter %02Xh at %.3f ms for %s (%02Xh), which takes %d", v & 0xff,
                      (double)t / 1e6, P.cur->name, P.cur->code, P.cur->nparams);
                return;
        }
        P.params[P.nparam++] = (uint8_t)v;
        if (P.nparam == P.cur->nparams)
                apply_params();
}

/* One host write, latched on the WR rising edge (p.10: "Reads data D by WR rise"). */
static void bus_write(uint64_t t)
{
        bool rs = P.lvl[S_RS] != 0, wide, img16;
        uint16_t v = 0;

        advance(t);
        if (P.lvl[S_CSB]) {
                if (P.lvl[S_RESETB]) {
                        P.writes_ignored++;
                        pwarn(W_WR_CSB_HIGH, "WR strobe at %.3f ms with CSB high ignored", (double)t / 1e6);
                }
                return;
        }
        if (!P.lvl[S_RESETB]) {
                pfail(F_BUS_IN_RESET, "write with CSB low at %.3f ms while RESETB is low (lost)", (double)t / 1e6);
                return;
        }
        P.writes++;
        if (P.gpio[S_RD] >= 0 && !P.lvl[S_RD])
                pfail(F_RD, "RD low during a write at %.3f ms (p.10: RD fixed at H for writes)", (double)t / 1e6);
        for (int i = 0; i < 16; i++)
                if (P.lvl[S_D00 + i])
                        v |= (uint16_t)(1u << i);
        wide = bus16();
        /* D15:8 must be L: always on the 8-bit bus (Table 10-1 (1)-(3)); on the 16-bit bus for commands and
         * parameters (p.16 footnote) and for the (4)-(6) image protocols. Only (7)/(8) use them. */
        img16 = wide && rs && P.cur && P.cur->nparams < 0 && P.loading && P.load_proto >= 5;
        if ((v & 0xff00u) && !img16)
                pfail(F_UPPER_BUS, "D15..D8 = %02Xh at a %s write at %.3f ms, must be L (p.12 Table 10-1, p.16)",
                      v >> 8, rs ? "data" : "command", (double)t / 1e6);
        if (!img16)
                v &= 0x00ffu;
        if (P.first_write_after_reset) {
                P.first_write_after_reset = false;
                if (!P.reset_seen)
                        pfail(F_NO_RESET, "first host write at %.3f ms without a RESETB low pulse (p.7 section 8: "
                              "RESET low through tON1 at power-up)", (double)t / 1e6);
                else if (t - P.t_reset_rise < T_ON2_NS)
                        pfail(F_TON2, "first write %.3f ms after RESETB rose; tON2 (RESET high -> NORMAL) typ 5 ms "
                              "(p.7 Table 8-1), T_RST_C 0.3 us (Table 7-2)", (double)(t - P.t_reset_rise) / 1e6);
        }
        if (!rs)
                do_command((uint8_t)v, t);
        else
                do_data(v, t);
}

/* ------------------------------------------------------------------ pin events and bus timing */
static uint32_t cycw_limit_x10(void)
{
        uint32_t l;

        if (!P.fload || !P.loading)
                return T_CYCW_NS * 10u;
        l = (uint32_t)P.load_ppw * 3125u / 10u;          /* 31.25 ns per pixel, x10 */
        return l < 625u ? 625u : l;
}

static void on_wr(int level, uint64_t t)
{
        if (!level) {
                if (P.disp_quiet_check) {
                        P.disp_quiet_check = false;
                        if (t - P.t_disp < T_DISP_QUIET_NS)
                                pwarn(W_DISP_500NS, "WR fell %llu ns after the DISP/DISPPTL write (p.11: 500 ns; "
                                      "host-timed edge, indicative only)", (unsigned long long)(t - P.t_disp));
                }
                if (!P.lvl[S_CSB] && t - P.t_ctl < T_AS_NS)
                        P.sio_tas_short++;
                P.t_prev_fall = P.t_fall;
                P.have_prev_fall = P.have_fall;
                P.t_fall = t;
                P.have_fall = true;
                return;
        }

        /* rising edge: timing of the cycle that ends here */
        if (P.have_fall && !P.lvl[S_CSB] && P.lvl[S_RESETB]) {
                uint64_t low = t - P.t_fall;
                bool burst = P.have_prev_fall && P.have_rise && (P.t_fall - P.t_prev_fall) < BURST_NS &&
                             low < BURST_NS;

                if (burst) {
                        uint64_t cyc = P.t_fall - P.t_prev_fall, high = P.t_fall - P.t_rise, ds = t - P.t_data;
                        uint32_t lim10 = cycw_limit_x10();
                        bool v_cyc = cyc * 10u < lim10, v_low = low < T_CPLW_NS, v_high = high < T_CPHW_NS,
                             v_ds = ds < T_DS_NS;
                        bool conf;

                        if (P.run_len && (cyc > P.run_ref ? cyc - P.run_ref : P.run_ref - cyc) <= PIO_RUN_TOL_NS) {
                                P.run_len++;
                        } else {
                                P.run_len = 1;
                                P.run_ref = cyc;
                        }
                        conf = P.run_len >= PIO_RUN_MIN;
                        P.burst_cycles++;
                        if (conf)
                                P.pio_cycles++;
                        tstat_add(&P.st_cyc, cyc, v_cyc);
                        tstat_add(&P.st_low, low, v_low);
                        tstat_add(&P.st_high, high, v_high);
                        tstat_add(&P.st_ds, ds, v_ds);
                        if (v_cyc || v_low || v_high || v_ds) {
                                if (conf)
                                        pfail(F_TIMING_PIO, "regular write burst at %.3f ms (%s, FLOAD=%u): tCYCW "
                                              "%llu ns (min %.1f), tCPLW %llu (min %u), tCPHW %llu (min %u), tDS %llu "
                                              "(min %u) ns (p.6 Table 7-1)", (double)t / 1e6,
                                              P.loading ? proto_desc(P.load_proto) : "command/parameter", P.fload,
                                              (unsigned long long)cyc, lim10 / 10.0, (unsigned long long)low,
                                              T_CPLW_NS, (unsigned long long)high, T_CPHW_NS,
                                              (unsigned long long)ds, T_DS_NS);
                                else
                                        pwarn(W_BURST_TIMING, "write cycle at %.3f ms: tCYCW %llu tCPLW %llu tCPHW "
                                              "%llu tDS %llu ns (irregular burst, not counted as PIO)",
                                              (double)t / 1e6, (unsigned long long)cyc, (unsigned long long)low,
                                              (unsigned long long)high, (unsigned long long)ds);
                        }
                } else {
                        P.run_len = 0;
                }
                P.last_cycle_burst = burst;
        }
        P.t_rise = t;
        P.have_rise = true;
        P.dh_pending = true;
        P.ctl_after_rise_pending = true;
        bus_write(t);
}

static void on_data_change(uint64_t t)
{
        if (P.dh_pending) {
                uint64_t dh = t - P.t_rise;

                P.dh_pending = false;
                if (P.last_cycle_burst) {
                        bool viol = dh < T_DH_NS;
                        tstat_add(&P.st_dh, dh, viol);
                        if (viol) {
                                if (P.run_len >= PIO_RUN_MIN)
                                        pfail(F_TIMING_PIO, "regular write burst at %.3f ms: tDH %llu ns (min %u, "
                                              "p.6 Table 7-1)", (double)t / 1e6, (unsigned long long)dh, T_DH_NS);
                                else
                                        pwarn(W_BURST_TIMING, "tDH %llu ns at %.3f ms (irregular burst)",
                                              (unsigned long long)dh, (double)t / 1e6);
                        }
                }
        }
        P.t_data = t;
}

static void on_ctl_change(uint64_t t)
{
        if (P.ctl_after_rise_pending) {
                P.ctl_after_rise_pending = false;
                if (t - P.t_rise < T_AH_NS)
                        P.sio_tah_short++;
        }
        P.t_ctl = t;
}

static void on_reset(int level, uint64_t t)
{
        advance(t);
        if (!level) {
                enter_reset(t);
                P.t_reset_fall = t;
                update_ack();
                return;
        }
        if (t - P.t_reset_fall < T_RST_MIN_NS)
                pfail(F_RESET_WIDTH, "RESETB low for %.3f us at %.3f ms, tRST min 1.5 us (p.7 Table 7-2)",
                      (double)(t - P.t_reset_fall) / 1e3, (double)t / 1e6);
        if (P.gpio[S_VDDL_EN] >= 0) {
                if (!P.lvl[S_VDDL_EN])
                        pwarn(W_TON1, "RESETB released at %.3f ms while VDDL_EN is low", (double)t / 1e6);
                else if (t - P.t_vddl_rise < T_ON1_NS)
                        pwarn(W_TON1, "RESETB released %.3f us after VDDL_EN rose; tON1 min 100 us after power-up "
                              "(p.7 Table 8-1; VDD itself is not visible to the model)",
                              (double)(t - P.t_vddl_rise) / 1e3);
        } else if (t < T_ON1_NS) {
                pwarn(W_TON1, "RESETB released %.3f us after power-up, tON1 min 100 us (p.7 Table 8-1)",
                      (double)t / 1e3);
        }
        P.pwr = PWR_STANDBY;
        P.reset_seen = true;
        P.t_reset_rise = t;
        P.first_write_after_reset = true;
        update_ack();
}

static void on_pin(void *ctx, int gpio, int level, uint64_t t)
{
        int s = (int)(intptr_t)ctx;

        (void)gpio;
        level = level ? 1 : 0;
        if (P.lvl[s] == level)
                return;
        P.lvl[s] = (uint8_t)level;
        if (s >= S_D00 && s <= S_D15) {
                on_data_change(t);
                return;
        }
        switch (s) {
        case S_WR:
                on_wr(level, t);
                break;
        case S_CSB:
                on_ctl_change(t);
                advance(t);
                update_ack();
                break;
        case S_RS:
                on_ctl_change(t);
                break;
        case S_RESETB:
                on_reset(level, t);
                break;
        case S_RD:
                if (!level && !P.lvl[S_CSB] && P.lvl[S_RESETB])
                        pfail(F_RD, "read cycle (RD low, CSB low) at %.3f ms: RAM / register read is not modelled",
                              (double)t / 1e6);
                break;
        case S_BUSSEL:
                if (P.pwr != PWR_RESET)
                        pwarn(W_BUSSEL_CHANGE, "BUSSEL changed to %d at %.3f ms outside reset", level,
                              (double)t / 1e6);
                break;
        case S_VDDL_EN:
                if (level)
                        P.t_vddl_rise = t;
                else if (P.pwr == PWR_NORMAL || P.pwr == PWR_STARTING)
                        pwarn(W_VDDL_EN_OFF, "VDDL_EN low at %.3f ms while the panel is on", (double)t / 1e6);
                break;
        default:
                break;
        }
}

/* ------------------------------------------------------------------ init / finish / snapshot */
static const char *wdesc(int w, char *buf, size_t n)
{
        switch (w) {
        case SIM_WIRE_LOW:   return "tied low";
        case SIM_WIRE_HIGH:  return "tied high";
        case SIM_WIRE_OTHER: return "on a net that is not an RP2350 GPIO";
        case SIM_WIRE_NC:    return "not connected";
        default:             snprintf(buf, n, "GPIO%d", w); return buf;
        }
}

static void check_power_pin(const char *name, int want)
{
        char b[32];
        int w = sim_wire(COMP, name);

        if (w != want)
                pfail(F_WIRING, "%s is %s (net '%s'), expected %s", name, wdesc(w, b, sizeof(b)),
                      sim_wire_net(COMP, name), want == SIM_WIRE_HIGH ? "a supply" : "GND");
}

void panel_ls060_init(void)
{
        char b[32];

        memset(&P, 0, sizeof(P));
        P.ram = malloc(NPIX);
        P.vis = malloc(NPIX);
        P.saved = malloc(NPIX);
        if (!P.ram || !P.vis || !P.saved) {
                sim_fail(COMP, "out of memory");
                return;
        }
        /* RAM content at power-up is not specified; start with the code shown as white. The visible image
         * starts white (normally white panel, p.3). */
        memset(P.ram, LS060_ONE_IS_WHITE ? 0x0f : 0x00, NPIX);
        memset(P.vis, 255, NPIX);
        memset(P.saved, 255, NPIX);
        P.ack_drv = P.ovs_drv = -1;
        regs_default();
        snprintf(P.frames_dir, sizeof(P.frames_dir), "%s/frames", sim_out_dir());
        PANEL_MKDIR(P.frames_dir);

        for (int s = 0; s < S_COUNT; s++) {
                P.wire[s] = sim_wire(COMP, sig_name[s]);
                P.gpio[s] = P.wire[s] >= 0 ? P.wire[s] : -1;
                P.lvl[s] = P.gpio[s] >= 0 ? (uint8_t)(sim_pin_level(P.gpio[s]) ? 1 : 0)
                                          : (uint8_t)(P.wire[s] == SIM_WIRE_HIGH);
        }

        /* signals the panel cannot work without, on MCU GPIOs */
        {
                static const int need[] = { S_WR, S_RS, S_D00, S_D00 + 1, S_D00 + 2, S_D00 + 3, S_D00 + 4,
                                            S_D00 + 5, S_D00 + 6, S_D00 + 7 };
                for (size_t i = 0; i < sizeof(need) / sizeof(need[0]); i++)
                        if (P.gpio[need[i]] < 0)
                                pfail(F_WIRING, "%s is %s; it must reach an RP2350 GPIO", sig_name[need[i]],
                                      wdesc(P.wire[need[i]], b, sizeof(b)));
        }
        if (P.gpio[S_CSB] < 0 && P.wire[S_CSB] != SIM_WIRE_LOW)
                pfail(F_WIRING, "CSB is %s (needs a GPIO, or GND for always selected)",
                      wdesc(P.wire[S_CSB], b, sizeof(b)));
        if (P.gpio[S_RESETB] < 0)
                pfail(F_WIRING, "RESETB is %s; the power sequence needs RESET low through tON1 and then high "
                      "(p.7 section 8)", wdesc(P.wire[S_RESETB], b, sizeof(b)));
        if (P.gpio[S_RD] < 0 && P.wire[S_RD] != SIM_WIRE_HIGH)
                pfail(F_WIRING, "RD is %s; it must be H during writes (p.10)", wdesc(P.wire[S_RD], b, sizeof(b)));
        if (P.gpio[S_BUSSEL] < 0 && P.wire[S_BUSSEL] != SIM_WIRE_LOW && P.wire[S_BUSSEL] != SIM_WIRE_HIGH)
                pfail(F_WIRING, "BUSSEL is %s (bus width undefined, p.12)", wdesc(P.wire[S_BUSSEL], b, sizeof(b)));
        for (int s = S_D00 + 8; s <= S_D15; s++) {
                int w = P.wire[s];
                if (P.gpio[s] >= 0 || w == SIM_WIRE_LOW)
                        continue;
                if (P.wire[S_BUSSEL] == SIM_WIRE_HIGH)
                        pfail(F_WIRING, "%s is %s on the 16-bit bus (BUSSEL tied high)", sig_name[s],
                              wdesc(w, b, sizeof(b)));
                else
                        pfail(F_WIRING, "%s is %s; in 8-bit mode D[15:8] must be fixed at L (p.12 Table 10-1)",
                              sig_name[s], wdesc(w, b, sizeof(b)));
        }
        if (P.gpio[S_VDDL_EN] < 0 && P.wire[S_VDDL_EN] != SIM_WIRE_HIGH)
                pfail(F_WIRING, "VDDL_EN is %s; it enables the power supply generation circuit (active high, p.4; "
                      "recommended tied to VDDIO)", wdesc(P.wire[S_VDDL_EN], b, sizeof(b)));
        for (int s = S_ACK; s <= S_OVSYNC; s++)
                if (P.gpio[s] < 0) {
                        pwarn(W_PIN, "%s output is %s, the host cannot see it", sig_name[s],
                              wdesc(P.wire[s], b, sizeof(b)));
                        sim_note(COMP, s == S_ACK ? "ACK_wiring" : "OVSYNC_wiring", "%s",
                                 wdesc(P.wire[s], b, sizeof(b)));
                }
        for (int i = 0; i < S_COUNT; i++)
                for (int j = i + 1; j < S_COUNT; j++)
                        if (P.gpio[i] >= 0 && P.gpio[i] == P.gpio[j])
                                pfail(F_WIRING, "%s and %s are both on GPIO%d", sig_name[i], sig_name[j], P.gpio[i]);
        check_power_pin("VDD", SIM_WIRE_HIGH);
        check_power_pin("VDDIO", SIM_WIRE_HIGH);
        check_power_pin("GND", SIM_WIRE_LOW);
        {
                static const char *const nc[] = { "N.C.(VPP)", "N.C.(OTPTEST)" };
                for (int i = 0; i < 2; i++) {
                        int w = sim_wire(COMP, nc[i]);
                        if (w == SIM_WIRE_HIGH || w >= 0)
                                pfail(F_WIRING, "%s is %s; the spec says No Connection (p.4)", nc[i],
                                      wdesc(w, b, sizeof(b)));
                        else if (w != SIM_WIRE_NC)
                                pwarn(W_PIN, "%s is %s; the spec says No Connection (p.4)", nc[i],
                                      wdesc(w, b, sizeof(b)));
                }
        }

        for (int s = 0; s < S_COUNT; s++)
                if (P.gpio[s] >= 0 && s != S_ACK && s != S_OVSYNC)
                        sim_pin_watch(P.gpio[s], on_pin, (void *)(intptr_t)s);

        if (!P.lvl[S_RESETB]) {
                P.pwr = PWR_RESET;
                P.t_reset_fall = 0;
        } else {
                P.pwr = PWR_STANDBY;
                P.first_write_after_reset = true;
        }
        update_ack();
        drive_ovsync(0);
        sim_add_ticker(ticker, NULL);
        P.inited = true;
        sim_log(COMP, "LS060S2UD01 model: BUSSEL %s, RD %s, CSB %s, RESETB %s, ACK %s, OVSYNC %s, VDDL_EN %s",
                P.gpio[S_BUSSEL] >= 0 ? "GPIO" : (P.wire[S_BUSSEL] == SIM_WIRE_HIGH ? "H (16-bit)" : "L (8-bit)"),
                P.gpio[S_RD] >= 0 ? "GPIO" : "strap", P.gpio[S_CSB] >= 0 ? "GPIO" : "strap",
                P.lvl[S_RESETB] ? "high" : "low", P.gpio[S_ACK] >= 0 ? "GPIO" : "-",
                P.gpio[S_OVSYNC] >= 0 ? "GPIO" : "-", P.gpio[S_VDDL_EN] >= 0 ? "GPIO" : "strap");
}

/* Host-order view of a physical image for a DISPDIR rotation (malloc'd). */
static uint8_t *host_view(const uint8_t *phys, uint8_t rot, uint32_t *w, uint32_t *h)
{
        uint8_t *out;

        logical_size(rot, w, h);
        out = malloc(NPIX);
        if (!out)
                return NULL;
        for (uint32_t ly = 0; ly < *h; ly++)
                for (uint32_t lx = 0; lx < *w; lx++) {
                        uint32_t px, py;
                        log_to_phys(rot, lx, ly, &px, &py);
                        out[ly * *w + lx] = phys[py * PHYS_W + px];
                }
        return out;
}

/* Save the panel image as the user sees it: the visible image (the last transfer; gate lines a running scan
 * has not reached yet still show the previous frame), turned back by the DISPDIR in force so that the host's
 * frame appears upright. Called from the scenario runner's thread. */
void panel_ls060_snapshot(const char *name)
{
        char path[1200];
        uint32_t w, h, hash = 2166136261u;          /* FNV-1a */
        uint64_t black = 0;
        uint8_t *img;

        sim_lock();
        if (!P.inited) {
                sim_unlock();
                return;
        }
        advance(sim_now_ns());
        img = host_view(P.vis, P.shown_rot, &w, &h);
        if (img) {
                char key[160];
                for (uint32_t i = 0; i < w * h; i++) {
                        if (img[i] < 128)
                                black++;
                        hash = (hash ^ img[i]) * 16777619u;
                }
                snprintf(path, sizeof(path), "%s/%s.png", P.frames_dir, name);
                if (!png_write_grey(path, (int)w, (int)h, img))
                        sim_log(COMP, "could not write %s", path);
                snprintf(key, sizeof(key), "snapshot_%s", name);
                sim_note(COMP, key, "%ux%u DISPDIR=%u black=%.4f hash=%08x frames=%llu t=%.3fs", w, h, P.shown_rot,
                         (double)black / (double)(w * h), hash, (unsigned long long)P.frames,
                         (double)sim_now_ns() / 1e9);
                free(img);
        }
        sim_unlock();
}

static void note_tstat(const char *key, const tstat_t *s, double limit)
{
        if (!s->n)
                return;
        sim_note(COMP, key, "n=%llu min=%llu max=%llu ns, limit %.1f, below limit %llu",
                 (unsigned long long)s->n, (unsigned long long)s->min, (unsigned long long)s->max, limit,
                 (unsigned long long)s->viol);
}

void panel_ls060_finish(void)
{
        char path[1200];
        uint32_t w, h, total_fail = 0, total_warn = 0;
        uint8_t *img;

        sim_lock();
        if (!P.inited) {
                sim_unlock();
                return;
        }
        advance(sim_now_ns());

        snprintf(path, sizeof(path), "%s/last.png", P.frames_dir);
        png_write_grey(path, PHYS_W, PHYS_H, P.vis);
        img = host_view(P.vis, P.shown_rot, &w, &h);
        if (img) {
                snprintf(path, sizeof(path), "%s/last_host_view.png", P.frames_dir);
                png_write_grey(path, (int)w, (int)h, img);
                free(img);
        }

        sim_note(COMP, "bus_mode", "%s, PRTCLSEL=%u (%s), DISPDIR=%u, DITHER=%u, MOVIE=%u, FLOAD=%u",
                 P.gpio[S_BUSSEL] >= 0 ? (bus16() ? "16-bit (BUSSEL GPIO, H)" : "8-bit (BUSSEL GPIO, L)")
                                       : (bus16() ? "16-bit (BUSSEL tied H)" : "8-bit (BUSSEL tied L)"),
                 P.prtclsel, proto_desc(P.prtclsel), P.dispdir, P.dither, P.movie, P.fload);
        sim_note(COMP, "power_state", "%s", pwr_name[P.pwr]);
        for (int i = 0; i < NCMD; i++)
                if (P.cmd_count[i]) {
                        char key[64];
                        snprintf(key, sizeof(key), "cmd_%s", cmd_tab[i].name);
                        sim_note(COMP, key, "%u", P.cmd_count[i]);
                }
        if (P.unknown_cmds)
                sim_note(COMP, "cmd_unknown", "%u", P.unknown_cmds);
        sim_note(COMP, "frames_displayed", "%llu (DISP %llu, DISPPTL %llu, MOVIE %llu, mixed-frame %llu)",
                 (unsigned long long)P.frames, (unsigned long long)P.frames_disp, (unsigned long long)P.frames_ptl,
                 (unsigned long long)P.frames_movie, (unsigned long long)P.frames_torn);
        sim_note(COMP, "ldimg", "%u loads, %u complete, writes last=%llu min=%llu max=%llu%s", P.ldimg_n,
                 P.ldimg_complete, (unsigned long long)P.ldimg_wr_last, (unsigned long long)P.ldimg_wr_min,
                 (unsigned long long)P.ldimg_wr_max, P.loading ? " (one load still open at the end)" : "");
        if (P.loading)
                sim_note(COMP, "ldimg_open_at_end", "%llu writes", (unsigned long long)P.load_writes);
        sim_note(COMP, "ovsync_pulses", "%llu", (unsigned long long)P.ovs_pulses);
        sim_note(COMP, "pngs_saved", "%u", P.png_n);
        sim_note(COMP, "host_writes", "%llu latched, %llu with CSB high ignored, %llu in bursts (<1 us), %llu in "
                 "regular PIO-like runs", (unsigned long long)P.writes, (unsigned long long)P.writes_ignored,
                 (unsigned long long)P.burst_cycles, (unsigned long long)P.pio_cycles);
        note_tstat("burst_tCYCW", &P.st_cyc, T_CYCW_NS);
        note_tstat("burst_tCPLW", &P.st_low, T_CPLW_NS);
        note_tstat("burst_tCPHW", &P.st_high, T_CPHW_NS);
        note_tstat("burst_tDS", &P.st_ds, T_DS_NS);
        note_tstat("burst_tDH", &P.st_dh, T_DH_NS);
        sim_note(COMP, "host_timed_tAS_tAH_short", "tAS<50ns %llu, tAH<10ns %llu (host-timed SIO, indicative only)",
                 (unsigned long long)P.sio_tas_short, (unsigned long long)P.sio_tah_short);
        for (int k = 0; k < F_COUNT; k++)
                if (P.fail_n[k]) {
                        char key[64];
                        snprintf(key, sizeof(key), "fail_%s", fail_name[k]);
                        sim_note(COMP, key, "%u", P.fail_n[k]);
                        total_fail += P.fail_n[k];
                }
        for (int k = 0; k < W_COUNT; k++)
                if (P.warn_n[k]) {
                        char key[64];
                        snprintf(key, sizeof(key), "warn_%s", warn_name[k]);
                        sim_note(COMP, key, "%u", P.warn_n[k]);
                        total_warn += P.warn_n[k];
                }
        sim_note(COMP, "violations", "%u failures, %u warnings", total_fail, total_warn);
        sim_unlock();
}
