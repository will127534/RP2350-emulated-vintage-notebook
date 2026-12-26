/* Headless Mac for network work (Linux / Raspberry Pi): the same umac core as the notebook, the modem port on a tty, a control socket.
 * macbench <rom> <disc> <tty|-> <control port> [w]     w = keep disc writes
 * Control lines (TCP, one command per line, answers "ok"): mv x y | down | up | click x y | dbl x y | key <mac code> <1|0> | type <text> |
 * ret | tab | cmd <char> | shot <pbm> | wait <ms> | stat | reset | quit | ins <drive 1..2> <image file> [1 = read only] | rem <drive> |
 * hasvol <drive>
 * bat <left> <right> (cell voltages in 10 mV, 0 = none) | wifi <-1 none, 0 not connected, 1..4 bars>: what the notebook's menu bar
 * strip (pico-mac src/menubar_battery.c, the same code) draws into the shots; nothing until one of the two is given
 * BENCH=<Mac seconds> in the environment: a repeatable run for comparing two builds of the CPU core (see main) */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <poll.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <signal.h>
#include "rom.h"
#include "umac.h"
#include "machw.h"
#include "disc.h"
#include "menubar_battery.h"

static uint8_t *ram, *rom, *disc;
static int tty = -1;
static uint8_t rxb[65536], txb[65536];
static unsigned rxh, rxt, txh, txt;
static uint64_t rxn, txn;
static FILE *slog;
static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
static int c_txspace(void) { return txh - txt < sizeof txb; }
static void c_tx(uint8_t d) { if (c_txspace()) { txb[txh++ % sizeof txb] = d; txn++; } }
static int c_rxavail(void) { return rxh != rxt; }
static uint8_t c_rx(void) { rxn++; return rxb[rxt++ % sizeof rxb]; }
static void ttypump(void)
{
        uint8_t b[512];
        int n;
        if (tty < 0) { txt = txh; return; }
        while (sizeof rxb - (rxh - rxt) > sizeof b && (n = read(tty, b, sizeof b)) > 0)
                for (int i = 0; i < n; i++) { rxb[rxh++ % sizeof rxb] = b[i]; if (slog) fputc(b[i], slog); }
        if (slog) fflush(slog);
        while (txh != txt) {
                unsigned p = txt % sizeof txb, l = txh - txt;
                if (l > sizeof txb - p) l = sizeof txb - p;
                if ((n = write(tty, txb + p, l)) <= 0) break;
                txt += n;
        }
}
static disc_descr_t card_disk[DISC_NUM_DRIVES];  /* what "ins" put in: stands for the image files on the notebook's card */
static void step(uint64_t us)           /* run the Mac in real time */
{
        static uint64_t lv, l1;
        static uint32_t opens;
        uint64_t end = now() + us;
        do {
                uint64_t t = now();
                umac_loop();
                if (disc_driver_opens() != opens) {     /* the Mac has started (again): the card's disks go back in, as sd_disks_poll() does */
                        opens = disc_driver_opens();
                        for (int i = 1; i < DISC_NUM_DRIVES; i++)
                                if (card_disk[i].media_present) { disc_set_media(i, &card_disk[i]); fprintf(stderr, "Mac started again: drive %d filled\n", i); }
                }
                ttypump();
                if (t - lv >= 16667) { umac_vsync_event(); lv = t; }
                if (t - l1 >= 1000000) { umac_1hz_event(); l1 = t; }
        } while (now() < end);
}
/* device manager trace: Open / Close / Read / Write / Control / Status calls and their results */
#include "m68k.h"
extern void (*umac_profile_instr_hook)(int pc);
static int tracing, wn;
static uint32_t watch;
static struct { uint32_t ret, pb; uint16_t op; } tr[8];
static uint32_t r32(uint32_t a) { a &= RAM_SIZE - 1; return ram[a] << 24 | ram[a + 1] << 16 | ram[a + 2] << 8 | ram[a + 3]; }
static uint16_t r16(uint32_t a) { a &= RAM_SIZE - 1; return ram[a] << 8 | ram[a + 1]; }

/* Stand-in for the notebook's settings service (trap $AFF1, pico-mac src/settings_service.c), so the Notebook app can be tried
 * here: a pretend keyboard light, a pretend modem that is connected, and three pretend networks found 1 s after a scan. */
static void wpstr(uint32_t a, const char *s) { size_t n = strlen(s); ram[a & (RAM_SIZE - 1)] = n; for (size_t i = 0; i < 32; i++) ram[(a + 1 + i) & (RAM_SIZE - 1)] = i < n ? s[i] : 0; }
void umac_service_call(void)
{
        static int level = -1, joined = 1;
        static double scan_t;
        static uint32_t seq;
        static char ssid[33] = "Home";
        static const char *nets[] = { "Home", "Cafe Free", "Neighbour 5G" };
        static const char *mice[] = { "MX Anywhere 3", "BT5.2 Mouse" };
        static int bt_state, bt_pick;
        static double bt_scan_t, bt_t;
        uint32_t sel = m68k_get_reg(NULL, M68K_REG_D0) & 0xffff, d1 = m68k_get_reg(NULL, M68K_REG_D1), a0 = m68k_get_reg(NULL, M68K_REG_A0) & (RAM_SIZE - 1);
        int32_t r = -1;
        switch (sel) {
        case 0: r = 0x564e4231; break;
        case 1: r = level; break;
        case 2: level = d1; r = 0; fprintf(stderr, "SVC backlight %d\n", level); break;
        case 3: ram[a0] = joined ? 3 : 6; ram[a0 + 1] = (uint8_t)(seq < 60 ? -49 + (int)(seq % 3) - 1 : -60);      /* wanders like a real reading, then drops */ ram[a0 + 2] = 192; ram[a0 + 3] = 168; ram[a0 + 4] = 50; ram[a0 + 5] = 187;
                wpstr(a0 + 6, joined ? ssid : ""); r = ++seq; break;
        case 4: scan_t = now() + 1e6; r = 0; break;
        case 5: if (now() < scan_t) break;
                r = d1 < 3 ? d1 : 3;
                for (int i = 0; i < r; i++) { ram[a0 + 36 * i] = (uint8_t)(-40 - 10 * i); ram[a0 + 36 * i + 1] = i == 1; wpstr(a0 + 36 * i + 2, nets[i]); }
                break;
        case 6: { int l = ram[a0], pl = ram[a0 + 1 + l]; memcpy(ssid, ram + a0 + 1, l); ssid[l] = 0; joined = 1;
                fprintf(stderr, "SVC join '%s', password of %d characters\n", ssid, pl); r = 0; break; }
        case 7: joined = 0; r = 0; fprintf(stderr, "SVC forget\n"); break;
        /* a pretend Bluetooth side: two mice found 1 s after Find; pairing the first works after 2 s, the second is refused */
        case 8: if (bt_state == 2 && now() >= bt_t) { bt_state = bt_pick ? 4 : 3; fprintf(stderr, "SVC bt %s\n", bt_pick ? "refused" : "connected"); }
                ram[a0] = bt_state; ram[a0 + 1] = bt_state == 4 ? 2 : 0; ram[a0 + 2] = (uint8_t)-55; wpstr(a0 + 3, bt_state ? mice[bt_pick] : ""); r = ++seq; break;
        case 9: bt_scan_t = now() + 1e6; r = 0; fprintf(stderr, "SVC bt find\n"); break;
        case 10: if (now() < bt_scan_t) break;
                r = d1 < 2 ? d1 : 2;
                for (int i = 0; i < r; i++) { ram[a0 + 36 * i] = (uint8_t)(-50 - 12 * i); ram[a0 + 36 * i + 1] = i == 0; wpstr(a0 + 36 * i + 2, mice[i]); }
                break;
        case 11: if (d1 > 1) break;
                bt_pick = d1; bt_state = 2; bt_t = now() + 2e6; r = 0; fprintf(stderr, "SVC bt pair %d\n", (int)d1); break;
        case 12: bt_state = 0; r = 0; fprintf(stderr, "SVC bt forget\n"); break;
        /* the Chat program's key file: "Chat Key.txt" beside this program stands for the one in the SD card's top folder */
        case 13: { FILE *f = fopen("Chat Key.txt", "rb"); uint8_t t[256];
                if (!f) break;
                r = fread(t, 1, d1 < sizeof t ? d1 : sizeof t, f); fclose(f);
                for (int i = 0; i < r; i++) ram[(a0 + i) & (RAM_SIZE - 1)] = t[i];
                fprintf(stderr, "SVC chat key file, %d bytes\n", (int)r); break; }
        }
        m68k_set_reg(M68K_REG_D0, (uint32_t)r);
}
static void hook(int pc)
{
        pc &= 0xffffff;
        if (watch) {
                static uint32_t lv[4]; static int lp[6];
                int ch = 0;
                for (int i = 0; i < 4; i++) { uint32_t v = r32(watch + 8 * i); if (v != lv[i]) { lv[i] = v; ch = 1; } }
                if (ch && wn++ < 60000) printf("watch %06x: %08x %08x %08x %08x  by pc %06x %06x %06x %06x ticks %u a7 %x\n", watch, lv[0], lv[1], lv[2], lv[3], lp[0], lp[1], lp[2], lp[3], r32(0x16a), m68k_get_reg(NULL, M68K_REG_A7));
                lp[5] = lp[4]; lp[4] = lp[3]; lp[3] = lp[2]; lp[2] = lp[1]; lp[1] = lp[0]; lp[0] = pc;
        }
        if (!tracing) return;
        for (int i = 0; i < 8; i++) if (tr[i].ret == (uint32_t)pc) {
                printf("   -> %04x result %d d0 %d\n", tr[i].op, (int16_t)r16(tr[i].pb + 16), (int16_t)m68k_get_reg(NULL, M68K_REG_D0));
                tr[i].ret = 0;
        }
        uint16_t op = pc < RAM_SIZE ? r16(pc) : (pc & 0xf00000) == 0x400000 ? rom[pc & 0x1ffff] << 8 | rom[(pc & 0x1ffff) + 1] : 0;
        if ((op & 0xf800) != 0xa000 || (op & 0xff) > 5 || (op & 0xff) == 0xff) return;
        uint32_t pb = m68k_get_reg(NULL, M68K_REG_A0) & 0xffffff;
        int ref = (int16_t)r16(pb + 24), t = op & 0xff;
        char nm[40] = "";
        if (t == 0) { uint32_t n = r32(pb + 18) & 0xffffff; int l = n < RAM_SIZE ? ram[n] : 0; if (l < 39 && n < RAM_SIZE) { memcpy(nm, ram + n + 1, l); nm[l] = 0; } else strcpy(nm, "(rom)"); }
        else if (ref < -9 || ref > -6) { if (tracing < 2 || ref >= 0) return; }
        printf("%06x %04x %s ref %d cs %d %s\n", pc, op, (const char *[]){ "Open", "Close", "Read", "Write", "Control", "Status" }[t], ref, t >= 4 ? (int16_t)r16(pb + 26) : (int)r32(pb + 36), nm);
        for (int i = 0; i < 8; i++) if (!tr[i].ret) { tr[i].ret = pc + 2; tr[i].pb = pb; tr[i].op = op; break; }
}
static int btn;
static void mouse_abs(int x, int y)     /* through the emulated mouse, like a real one */
{
        for (int tries = 0; tries < 400; tries++) {
                int cy = (int16_t)(ram[0x828] << 8 | ram[0x829]), cx = (int16_t)(ram[0x82a] << 8 | ram[0x82b]), dx = x - cx, dy = y - cy;
                if (!dx && !dy) break;
                if (dx > 12) dx = 12;
                if (dx < -12) dx = -12;
                if (dy > 12) dy = 12;
                if (dy < -12) dy = -12;
                umac_mouse(dx, -dy, btn);
                step(17000);
        }
}
static void key(int c, int d) { umac_kbd_event(c << 1 | 1, d); step(45000); }
static const struct { char c; uint8_t k, s; } km[] = {
        {'a',0,0},{'s',1,0},{'d',2,0},{'f',3,0},{'h',4,0},{'g',5,0},{'z',6,0},{'x',7,0},{'c',8,0},{'v',9,0},{'b',11,0},{'q',12,0},{'w',13,0},{'e',14,0},{'r',15,0},{'y',16,0},{'t',17,0},
        {'1',18,0},{'2',19,0},{'3',20,0},{'4',21,0},{'6',22,0},{'5',23,0},{'=',24,0},{'9',25,0},{'7',26,0},{'-',27,0},{'8',28,0},{'0',29,0},{']',30,0},{'o',31,0},{'u',32,0},{'[',33,0},{'i',34,0},{'p',35,0},
        {'l',37,0},{'j',38,0},{'\'',39,0},{'k',40,0},{';',41,0},{'\\',42,0},{',',43,0},{'/',44,0},{'n',45,0},{'m',46,0},{'.',47,0},{' ',49,0},{'`',50,0},
        {':',41,1},{'_',27,1},{'*',28,1},{'(',25,1},{')',29,1},{'&',26,1},{'?',44,1},{'!',18,1},{'@',19,1},{'#',20,1},{'+',24,1},{'"',39,1},{'%',23,1}};
static void typec(char c)
{
        int up = c >= 'A' && c <= 'Z';
        if (up) c += 32;
        for (unsigned i = 0; i < sizeof km / sizeof *km; i++) if (km[i].c == c) {
                int s = up || km[i].s;
                if (s) key(56, 1);
                key(km[i].k, 1); key(km[i].k, 0);
                if (s) key(56, 0);
                return;
        }
}
static void button(int d) { btn = d; umac_mouse(0, 0, d); step(60000); }
static int sim_left, sim_right, sim_wifi = -1;
static void shot(const char *p)
{
        static uint8_t fb[DISP_WIDTH * DISP_HEIGHT / 8];
        FILE *f = fopen(p, "wb");
        if (!f) return;
        memcpy(fb, ram + umac_get_fb_offset(), sizeof fb);
        /* the notebook's menu bar strip, as its firmware draws it on the way to the panel (there 1 = white) */
        for (int i = 0; i < DISP_WIDTH / 8 * 20; i++) fb[i] = ~fb[i];
        menubar_status_draw(fb, sim_left, sim_right, sim_wifi);
        for (int i = 0; i < DISP_WIDTH / 8 * 20; i++) fb[i] = ~fb[i];
        fprintf(f, "P4\n%d %d\n", DISP_WIDTH, DISP_HEIGHT);
        fwrite(fb, 1, sizeof fb, f);
        fclose(f);
}
static int run(char *l, char *out)
{
        int a = 0, b = 0;
        char *s = strchr(l, ' ');
        s = s ? s + 1 : l + strlen(l);
        sscanf(s, "%d %d", &a, &b);
        strcpy(out, "ok\n");
#define IS(x) (!strncmp(l, x, strlen(x)) && (l[strlen(x)] == ' ' || !l[strlen(x)]))
        if (IS("mv")) { mouse_abs(a, b); step(50000); }
        else if (IS("down")) button(1);
        else if (IS("up")) button(0);
        else if (IS("click")) { mouse_abs(a, b); step(60000); button(1); button(0); step(150000); }
        else if (IS("dbl")) { mouse_abs(a, b); step(60000); button(1); button(0); button(1); button(0); step(150000); }
        else if (IS("key")) key(a, b);
        else if (IS("type")) while (*s) typec(*s++);
        else if (IS("ret")) { key(36, 1); key(36, 0); }
        else if (IS("tab")) { key(48, 1); key(48, 0); }
        else if (IS("cmd")) { key(55, 1); typec(*s); key(55, 0); }
        else if (IS("shot")) shot(s);
        else if (IS("wait")) step(a * 1000ull);
        else if (IS("bat")) { sim_left = a; sim_right = b; }
        else if (IS("wifi")) sim_wifi = a;
        else if (IS("reset")) umac_reset();
        else if (IS("stat")) { extern void scc_debug(char *); char d[120]; scc_debug(d); sprintf(out, "ok to-modem %llu from-modem %llu waiting %u scc %s\n", (unsigned long long)txn, (unsigned long long)rxn, rxh - rxt, d); }
        else if (IS("trace")) { tracing = a; memset(tr, 0, sizeof tr); }
        else if (IS("pc")) {
                extern volatile uint32_t debug_guest_pc, debug_guest_sr, debug_guest_a7;
                int k = sprintf(out, "ok ticks %08x", ram[0x16a] << 24 | ram[0x16b] << 16 | ram[0x16c] << 8 | ram[0x16d]);
                for (int i = 0; i < 12; i++) { k += sprintf(out + k, " %06x", debug_guest_pc & 0xffffff); step(3000); }
                sprintf(out + k, " sr %04x sp %06x\n", debug_guest_sr, debug_guest_a7 & 0xffffff);
        }
        else if (IS("peek")) { unsigned x = 0, l = 16; sscanf(s, "%x %u", &x, &l); int k = sprintf(out, "ok"); for (unsigned i = 0; i < l && i < 80; i++) k += sprintf(out + k, " %02x", ram[(x + i) & (RAM_SIZE - 1)]); sprintf(out + k, "\n"); }
        else if (IS("ins")) {           /* ins <drive 1..2> <image file> [ro] : put a disk image in an extra drive */
                char path[256] = ""; int ro = 0; sscanf(s, "%d %255s %d", &a, path, &ro);
                int fd = open(path, ro ? O_RDONLY : O_RDWR); struct stat st;
                if (fd < 0 || fstat(fd, &st)) strcpy(out, "? cannot open\n");
                else { disc_descr_t dd = {0}; dd.base = mmap(0, st.st_size, PROT_READ | PROT_WRITE, ro ? MAP_PRIVATE : MAP_SHARED, fd, 0); dd.size = st.st_size; dd.read_only = ro; dd.media_present = 1; disc_set_media(a, &dd); if (a > 0 && a < DISC_NUM_DRIVES) card_disk[a] = dd; }
        }
        else if (IS("rem")) { disc_descr_t dd = {0}; disc_set_media(a, &dd); if (a > 0 && a < DISC_NUM_DRIVES) card_disk[a] = dd; }   /* rem <drive> : take the media away */
        else if (IS("hasvol")) sprintf(out, "ok drive %d volume %d\n", a, disc_drive_has_volume(a));
        else if (IS("quit")) return 1;
        else strcpy(out, "? unknown\n");
        return 0;
}
int main(int c, char **v)
{
        if (c < 5) { fprintf(stderr, "usage: macbench rom disc tty|- port [w]\n"); return 1; }
        signal(SIGPIPE, SIG_IGN);
        struct stat sb;
        int f = open(v[1], O_RDONLY);
        fstat(f, &sb);
        rom = mmap(0, sb.st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, f, 0);
        if (rom == MAP_FAILED || rom_patch(rom)) { puts("rom"); return 1; }
        ram = mmap(0, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        int wr = c > 5;
        f = open(v[2], wr ? O_RDWR : O_RDONLY);
        if (f < 0) { perror(v[2]); return 1; }
        fstat(f, &sb);
        disc = mmap(0, sb.st_size, PROT_READ | PROT_WRITE, wr ? MAP_SHARED : MAP_PRIVATE, f, 0);
        disc_descr_t d[DISC_NUM_DRIVES] = {0};
        d[0].base = disc; d[0].media_present = 1; d[0].size = sb.st_size;
        d[0].fixed_media = 1;           /* as the notebook's flash disk: the Mac cannot eject it, so Restart finds it again */
        if (strcmp(v[3], "-")) {
                tty = open(v[3], O_RDWR | O_NOCTTY | O_NONBLOCK);
                if (tty < 0) { perror(v[3]); return 1; }
                struct termios t;
                tcgetattr(tty, &t); cfmakeraw(&t); t.c_cflag |= CLOCAL | CREAD; t.c_cflag &= ~CRTSCTS; cfsetspeed(&t, B460800); tcsetattr(tty, TCSANOW, &t); tcflush(tty, TCIOFLUSH);
        }
        struct umac_serial s = { c_txspace, c_tx, c_rxavail, c_rx };
        slog = fopen("serial.in", "wb");
        umac_set_serial(&s);
        umac_profile_instr_hook = hook;
        if (getenv("WATCH")) watch = strtoul(getenv("WATCH"), 0, 16);
        umac_init(ram, rom, d);
        if (getenv("SPEED")) umac_speed_x16 = atoi(getenv("SPEED"));     /* Mac clock cycles per microsecond x 16 (128 = a Mac Plus, the notebook runs near 450) */
        if (getenv("BENCH")) {
                /* BENCH=<Mac seconds> [KEYS="ms:code:down ..."]: run on the Mac's own time only, so two builds of the CPU
                 * core can be compared: a line with a hash of RAM and the registers every 5 Mac seconds, then a screen
                 * shot in bench.pbm. The same lines from both builds = the same Mac, instruction for instruction. */
                uint64_t lim = strtoull(getenv("BENCH"), 0, 10) * 1000000ull, lv = 0, l1 = 0, t0 = now(), ck = 5000000;
                struct { uint64_t t; int c, d; } ev[64];
                int ne = 0, ie = 0;
                if (getenv("KEYS")) {
                        char *k = strdup(getenv("KEYS")), *q = strtok(k, " ");
                        for (; q && ne < 64; q = strtok(0, " ")) { unsigned long long t; sscanf(q, "%llu:%d:%d", &t, &ev[ne].c, &ev[ne].d); ev[ne++].t = t * 1000; }
                }
                while (umac_get_global_time_us() < lim) {
                        uint64_t g = umac_get_global_time_us();
                        umac_loop();
                        if (g - lv >= 16667) { umac_vsync_event(); lv = g; }
                        if (g - l1 >= 1000000) { umac_1hz_event(); l1 = g; }
                        while (ie < ne && g >= ev[ie].t) { umac_kbd_event(ev[ie].c << 1 | 1, ev[ie].d); ie++; }
                        if (g >= ck) {
                                uint64_t h = 1469598103934665603ull;
                                for (unsigned i = 0; i < RAM_SIZE; i++) h = (h ^ ram[i]) * 1099511628211ull;
                                printf("CK %3llu s ram %016llx pc %06x sr %04x d0 %08x a7 %08x\n", (unsigned long long)(ck / 1000000), (unsigned long long)h,
                                       m68k_get_reg(NULL, M68K_REG_PC) & 0xffffff, m68k_get_reg(NULL, M68K_REG_SR), m68k_get_reg(NULL, M68K_REG_D0), m68k_get_reg(NULL, M68K_REG_A7));
                                ck += 5000000;
                        }
                }
                fprintf(stderr, "BENCH %.3f Mac seconds in %.3f s\n", umac_get_global_time_us() / 1e6, (now() - t0) / 1e6);
                shot("bench.pbm");
                return 0;
        }
        int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1, cs = -1;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(atoi(v[4])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
        if (bind(ls, (void *)&a, sizeof a) || listen(ls, 1)) { perror("port"); return 1; }
        fcntl(ls, F_SETFL, O_NONBLOCK);
        static char lb[4096], out[512];
        setvbuf(stdout, 0, _IOLBF, 0);
        int n = 0;
        for (;;) {
                step(20000);
                if (cs < 0) { cs = accept(ls, 0, 0); if (cs >= 0) { fcntl(cs, F_SETFL, O_NONBLOCK); n = 0; } continue; }
                int k = read(cs, lb + n, sizeof lb - 1 - n);
                if (k == 0) { close(cs); cs = -1; continue; }
                if (k > 0) n += k;
                lb[n > 0 ? n : 0] = 0;
                char *e;
                while ((e = strchr(lb, '\n'))) {
                        *e = 0;
                        if (run(lb, out)) { if (wr) msync(disc, sb.st_size, MS_SYNC); return 0; }
                        if (write(cs, out, strlen(out)) < 0) {}
                        n -= e + 1 - lb;
                        memmove(lb, e + 1, n + 1);
                }
        }
}
