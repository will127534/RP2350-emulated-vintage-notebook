/* Headless PowerBook 100 for the Pi (umac src/pb100.c), a sister of macbench.c: the same control socket, so mac.py drives it.
 * pbbench <rom> <control port> [disk image[:ro] ...]     up to 3 disks, the first is the start-up disk; an image is written
 * through to its file unless it has :ro
 * Control lines (TCP, one command per line, answers "ok ..."): shot <pbm> | wait <ms> | pc | peek <hex addr> [n] | regs |
 * trace <0|1|2> | quit | mv x y | down | up | click x y | dbl x y | key <mac code> <1|0> | type <text> | ret | tab | cmd <char> |
 * where (the pointer's place) | ins <drive 1..2> <image> [1 = read only] | rem <drive> |
 * warp <1|0>: as fast as the Pi can (the default, good for starting and installing) or in real time (for sound) |
 * rec <file> starts and rec ends a recording of the sound chip (raw signed 16-bit, 22257 Hz, one channel) |
 * bat <voltage byte> <charger 0|1> (what the power manager reports: volts = 5.12 + byte / 100)
 * PBWATCH=<vector> prints the last 64 instruction addresses when that processor exception is taken (5 = divide by zero).
 * PBBADROM=1 spoils the ROM's checksum: the ROM's failed-start screen (sad Mac).
 * PBTRACE=<n> in the environment sets the trace level from the start; SPEED=<x16> the processor speed as in macbench. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "pb100.h"
#include "umac.h"

extern int umac_speed_x16;
extern volatile uint32_t debug_guest_pc, debug_guest_sr, debug_guest_a7;
unsigned int cpu_read_byte(unsigned int address);

static uint8_t *ram, *rom;
static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }

static FILE *rec;                       /* "rec <file>": the sound chip's output as 16-bit samples, 22257 a second, until "rec" */
static unsigned rec_n, rec_on;
static int warp = 1;                    /* 1: the Mac runs as fast as the Pi can (its clock far ahead of its screen ticks);
                                         * "warp 0": in real time, which sound needs */
static int stopped;
static void step(uint64_t us)           /* run the Mac in real time */
{
        static uint64_t lv, l1;
        uint64_t end = now() + us;
        do {
                uint64_t t = now();
                if (!warp) {            /* real time: the Mac's clock may not run ahead of the wall clock */
                        static uint64_t w0, m0;
                        uint64_t m = pb100_time_us();
                        if (!w0 || t - w0 > m - m0 + 250000) { w0 = t; m0 = m; }       /* first time, or far behind: start again here */
                        if (m - m0 > t - w0) { usleep(200); goto events; }
                }
                if (!stopped && pb100_loop()) { stopped = 1; fprintf(stderr, "machine stopped\n"); pb100_dump_trace(stderr); }
                if (stopped) { usleep(1000); continue; }
events:
                if (t - lv >= 16625) {
                        int16_t snd[370];
                        int on = pb100_sound_frame(snd, 370);
                        if (rec) { fwrite(snd, 2, 370, rec); rec_n += 370; rec_on += on; }
                        pb100_vsync_event(); lv = t;
                }
                if (t - l1 >= 1000000) { pb100_1hz_event(); l1 = t; }
        } while (now() < end);
}

static void shot(const char *path)
{
        FILE *f = fopen(path, "wb");
        if (!f) return;
        fprintf(f, "P4\n%d %d\n", PB_WIDTH, PB_HEIGHT);
        fwrite(pb100_vram(), 1, PB_WIDTH * PB_HEIGHT / 8, f);
        fclose(f);
}

/* input, by the Mac's own key codes (ADB): the table is nbdrive.py's */
static int button;
static int mouse_at(int *x, int *y) { *y = (int16_t)(ram[0x830] << 8 | ram[0x831]); *x = (int16_t)(ram[0x832] << 8 | ram[0x833]); return 0; }
static void mouse_to(int tx, int ty)
{
        for (int i = 0; i < 600; i++) {
                int x, y;
                mouse_at(&x, &y);
                int dx = tx - x, dy = ty - y;
                if (!dx && !dy) break;
                /* far away in steps of 4, near in single steps: the Mac scales larger movements up, and a bigger
                 * last step swung to and fro around the target */
                int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
                dx = dx ? (dx < 0 ? -1 : 1) * (ax > 12 ? 4 : 1) : 0;
                dy = dy ? (dy < 0 ? -1 : 1) * (ay > 12 ? 4 : 1) : 0;
                pb100_mouse(dx, dy, button);
                step(25000);
        }
}
static void press(int b) { button = b; pb100_mouse(0, 0, b); step(120000); }
static const char KEYS[] = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\0lj'k;\\,/nm.\t `";
static const char SHIFTED[] = "~!@#$%^&*()_+{}|:\"<>?", UNSHIFTED[] = "`1234567890-=[]\\;',./";
static void tap(int code, int shift, int cmd)
{
        if (shift) { pb100_key(0x38, 1); step(40000); }
        if (cmd) { pb100_key(0x37, 1); step(40000); }
        pb100_key(code, 1); step(60000); pb100_key(code, 0); step(60000);
        if (cmd) { pb100_key(0x37, 0); step(40000); }
        if (shift) { pb100_key(0x38, 0); step(40000); }
}
static void type_char(int c, int cmd)
{
        int shift = 0;
        const char *p;
        if (c >= 'A' && c <= 'Z') { shift = 1; c += 32; }
        else if (c && (p = strchr(SHIFTED, c))) { shift = 1; c = UNSHIFTED[p - SHIFTED]; }
        for (int i = 0; i < (int)sizeof KEYS - 1; i++)
                if (KEYS[i] == c && c) { tap(i, shift, cmd); return; }
}

/* A stand-in for the Wi-Fi modem on the Mac's modem port: every line that starts with AT is answered with OK, and what the Mac
 * sends is written to the log. Enough to see whether the serial chip carries bytes both ways. */
static char m_line[128]; static int m_n;
static uint8_t m_rx[256]; static unsigned m_h, m_t;
static int m_txspace(void) { return 1; }
static void m_tx(uint8_t d)
{
        fprintf(stderr, "MODEM <- %02x '%c'\n", d, d >= 32 && d < 127 ? d : '.');
        if (d == '\r') {
                m_line[m_n] = 0;
                if (strstr(m_line, "AT") || strstr(m_line, "at"))   /* anywhere: a stray byte may come first */
                        for (const char *r = "\r\nOK\r\n"; *r; r++) m_rx[m_h++ % sizeof m_rx] = (uint8_t)*r;
                m_n = 0;
        } else if (m_n < (int)sizeof m_line - 1 && d != '\n') m_line[m_n++] = (char)d;
}
static int m_rxavail(void) { return m_h != m_t; }
static uint8_t m_rxget(void) { uint8_t d = m_rx[m_t++ % sizeof m_rx]; fprintf(stderr, "MODEM -> %02x\n", d); return d; }

/* A stand-in for the notebook's settings service (trap $AFF1, pico-mac src/settings_service.c), enough for the Notebook
 * program's keyboard light; everything else answers -1 (no modem here). */
#include "m68k.h"
void umac_service_call(void)
{
        static int level = -1;
        uint32_t sel = m68k_get_reg(NULL, M68K_REG_D0) & 0xffff, d1 = m68k_get_reg(NULL, M68K_REG_D1);
        int32_t r = -1;
        switch (sel) {
        case 0: r = 0x564e4231; break;
        case 1: r = level; break;
        case 2: level = (int)d1; r = 0; break;
        }
        m68k_set_reg(M68K_REG_D0, (uint32_t)r);
}

static void command(char *l, char *out)
{
        char *s = strchr(l, ' ');
        int a = 0;
        strcpy(out, "ok\n");
        if (s) { *s++ = 0; a = atoi(s); } else s = "";
        if (!strcmp(l, "shot")) shot(s);
        else if (!strcmp(l, "wait")) step((uint64_t)a * 1000);
        else if (!strcmp(l, "trace")) pb_trace = a;
        else if (!strcmp(l, "warp")) warp = a;
        else if (!strcmp(l, "prof")) {          /* needs PBWATCH=-1; prints and clears the counts */
                extern uint32_t pb_pc_hist[5];
                uint64_t t = 0; for (int i = 0; i < 5; i++) t += pb_pc_hist[i];
                int k = sprintf(out, "ok");
                for (int i = 0; i < 5; i++) { k += sprintf(out + k, " %s%d %.1f%%", i < 4 ? "rom" : "ram", i < 4 ? i : 0, t ? 100.0 * pb_pc_hist[i] / t : 0.0); pb_pc_hist[i] = 0; }
                sprintf(out + k, " of %llu\n", (unsigned long long)t);
        }
        else if (!strcmp(l, "mv")) { int x = 0, y = 0; sscanf(s, "%d %d", &x, &y); mouse_to(x, y); }
        else if (!strcmp(l, "down")) press(1);
        else if (!strcmp(l, "up")) press(0);
        else if (!strcmp(l, "click") || !strcmp(l, "dbl")) {
                int x = 0, y = 0; sscanf(s, "%d %d", &x, &y); mouse_to(x, y);
                press(1); press(0);
                if (l[0] == 'd') { press(1); press(0); }
        }
        else if (!strcmp(l, "key")) { int c = 0, d = 1; sscanf(s, "%d %d", &c, &d); pb100_key(c, d); step(60000); }
        else if (!strcmp(l, "type")) { for (; *s; s++) type_char(*s, 0); }
        else if (!strcmp(l, "ret")) tap(0x24, 0, 0);
        else if (!strcmp(l, "tab")) tap(0x30, 0, 0);
        else if (!strcmp(l, "cmd")) type_char(*s, 1);
        else if (!strcmp(l, "where")) { int x, y; mouse_at(&x, &y); sprintf(out, "ok %d %d\n", x, y); }
        else if (!strcmp(l, "regs")) pb100_dump_trace(stderr);
        else if (!strcmp(l, "pc")) {
                int k = sprintf(out, "ok");
                for (int i = 0; i < 12; i++) { k += sprintf(out + k, " %06x", debug_guest_pc & 0xffffff); step(3000); }
                sprintf(out + k, " sr %04x sp %06x\n", debug_guest_sr, debug_guest_a7 & 0xffffff);
        }
        else if (!strcmp(l, "peek")) {
                unsigned x = 0, n = 16;
                sscanf(s, "%x %u", &x, &n);
                int k = sprintf(out, "ok");
                for (unsigned i = 0; i < n && i < 80; i++) k += sprintf(out + k, " %02x", cpu_read_byte(x + i));
                sprintf(out + k, "\n");
        }
        else if (!strcmp(l, "ins")) {           /* ins <drive 1..2> <image file> [1 = read only] : put a disk in an extra drive */
                char path[256] = ""; int ro = 0; sscanf(s, "%d %255s %d", &a, path, &ro);
                int fd = open(path, ro ? O_RDONLY : O_RDWR); struct stat st;
                if (a < 1 || a >= DISC_NUM_DRIVES || fd < 0 || fstat(fd, &st)) strcpy(out, "? cannot open\n");
                else { disc_descr_t dd = {0}; dd.base = mmap(0, st.st_size, PROT_READ | PROT_WRITE, ro ? MAP_PRIVATE : MAP_SHARED, fd, 0);
                       dd.size = st.st_size; dd.read_only = ro; dd.media_present = 1; disc_set_media(a, &dd); }
        }
        else if (!strcmp(l, "rem")) { disc_descr_t dd = {0}; if (a >= 1 && a < DISC_NUM_DRIVES) disc_set_media(a, &dd); }
        else if (!strcmp(l, "rec")) {
                extern volatile uint32_t pb_asc_writes, pb_asc_irqs, pb_asc_underruns;
                if (rec) { fclose(rec); rec = 0; sprintf(out, "ok %u samples, %u ticks with sound, chip writes %u interrupts %u ran dry %u\n", rec_n, rec_on, (unsigned)pb_asc_writes, (unsigned)pb_asc_irqs, (unsigned)pb_asc_underruns); }
                if (*s) { rec = fopen(s, "wb"); rec_n = rec_on = 0; }
        }
        else if (!strcmp(l, "bat")) {           /* bat <voltage byte> <charger 0|1> : volts = 5.12 + byte / 100 */
                int v = 176, c = 1; sscanf(s, "%d %d", &v, &c); pb100_battery.volts_byte = (uint8_t)v; pb100_battery.charger = (uint8_t)c;
        }
        else if (!strcmp(l, "quit")) exit(0);
        else strcpy(out, "? unknown\n");
}

int main(int argc, char **argv)
{
        if (argc < 3) { fprintf(stderr, "pbbench <rom> <control port>\n"); return 1; }
        signal(SIGPIPE, SIG_IGN);
        ram = calloc(1, PB_RAM_SIZE + PB_VRAM_SIZE);    /* the screen memory follows the RAM (pb100.c) */
        rom = calloc(1, PB_ROM_SIZE);
        FILE *f = fopen(argv[1], "rb");
        if (!f || fread(rom, 1, PB_ROM_SIZE, f) != PB_ROM_SIZE) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
        fclose(f);
        if (getenv("PBTRACE")) pb_trace = atoi(getenv("PBTRACE"));
        if (getenv("PBWATCH")) pb_watch_vector = atoi(getenv("PBWATCH"));
        if (getenv("SPEED")) umac_speed_x16 = atoi(getenv("SPEED"));
        pb100_rom_patch(rom);
        if (getenv("PBBADROM")) rom[3] ^= 1;    /* wrong checksum: shows the ROM's failed-start screen (sad Mac) */
        static disc_descr_t discs[DISC_NUM_DRIVES];
        for (int i = 3; i < argc && i - 3 < DISC_NUM_DRIVES; i++) {     /* <file> written through, <file>:ro kept as it is */
                char path[512];
                int ro = 0, fd;
                struct stat st;
                snprintf(path, sizeof path, "%s", argv[i]);
                if (strlen(path) > 3 && !strcmp(path + strlen(path) - 3, ":ro")) { ro = 1; path[strlen(path) - 3] = 0; }
                if ((fd = open(path, ro ? O_RDONLY : O_RDWR)) < 0 || fstat(fd, &st)) { fprintf(stderr, "cannot open %s\n", path); return 1; }
                discs[i - 3].base = mmap(0, st.st_size, PROT_READ | PROT_WRITE, ro ? MAP_PRIVATE : MAP_SHARED, fd, 0);
                discs[i - 3].size = st.st_size; discs[i - 3].read_only = ro; discs[i - 3].media_present = 1;
                discs[i - 3].fixed_media = i == 3;
        }
        { static const struct umac_serial ms = { m_txspace, m_tx, m_rxavail, m_rxget }; umac_set_serial(&ms); }
        pb100_init(ram, rom, discs);
        { time_t t = time(0); struct tm lt; localtime_r(&t, &lt); pb100_set_seconds((uint32_t)(t + lt.tm_gmtoff) + 2082844800u); }

        int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
        struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(atoi(argv[2])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(ls, (struct sockaddr *)&sa, sizeof sa) || listen(ls, 1)) { perror("bind"); return 1; }
        fcntl(ls, F_SETFL, O_NONBLOCK);
        int c = -1;
        char line[512], out[1024];
        int ll = 0;
        for (;;) {
                step(2000);
                if (c < 0) { c = accept(ls, 0, 0); if (c >= 0) { fcntl(c, F_SETFL, O_NONBLOCK); ll = 0; } continue; }
                char ch;
                int n;
                while ((n = read(c, &ch, 1)) == 1) {
                        if (ch == '\n') {
                                line[ll] = 0; ll = 0;
                                command(line, out);
                                if (write(c, out, strlen(out)) < 0) { close(c); c = -1; break; }
                        } else if (ll < (int)sizeof line - 1 && ch != '\r') line[ll++] = ch;
                }
                if (c >= 0 && n == 0) { close(c); c = -1; }
        }
}
