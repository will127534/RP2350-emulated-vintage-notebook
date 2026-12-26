/* umac SDL2 main application
 *
 * Opens an SDL2 window, allocates RAM/loads and patches ROM, routes
 * mouse/keyboard updates to umac, and blits framebuffer to the
 * display.
 *
 * Copyright 2024 Matt Evans
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <fcntl.h>
#include <getopt.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include "SDL.h"

#include "rom.h"
#include "umac.h"
#include "machw.h"
#include "disc.h"
#include "unix_audio.h"

#include "keymap_sdl.h"
#include "m68k.h"

static void     print_help(char *n)
{
        printf("Syntax: %s <options>\n"
               "\t-r <rom path>\t\tDefault 'rom.bin'\n"
               "\t-W <rom dump path>\tDump ROM after patching\n"
               "\t-d <disc path>\n"
               "\t-w\t\t\tEnable persistent disc writes (default R/O)\n"
               "\t-i\t\t\tDisassembled instruction trace\n"
               "\t-H\t\t\tHeadless mode (no SDL window/renderer)\n"
               "\t-a <wav path>\t\tWrite guest audio bridge output to WAV\n"
               "\t-s <pbm path>\t\tDump final framebuffer to PBM\n"
               "\t-I <script path>\tReplay scripted input events\n"
               "\t-t <seconds>\t\tExit after N seconds\n"
               "\t-l <auto|0|1>\t\tGuest audio byte-lane mode\n"
               "\t-P <frames>\t\tProfile Bad Apple per-tick cycles over N frames then exit\n", n);
}

#define DISP_SCALE      2

static uint32_t framebuffer[DISP_WIDTH*DISP_HEIGHT];

enum input_action_type {
        INPUT_ACT_MOVE,
        INPUT_ACT_BUTTON,
        INPUT_ACT_KEY,
	INPUT_ACT_MOVETO,
	INPUT_ACT_LAUNCH,
};

struct input_action {
        uint64_t at_usec;
        enum input_action_type type;
        int a;
        int b;
};

#define MAX_INPUT_ACTIONS 1024

/* ---------- Bad Apple per-tick cycle profiler ------------------------
 * Enabled with -P <frames>. Hooks into Musashi's instruction callback
 * (gated by PROFILE_INSTR_HOOK in the umac/Makefile build) to measure
 * the cycle cost of each tick_loop iteration inside the Bad Apple
 * player, bucketed by V_FRAME_MOD. The player itself is unchanged —
 * we locate its diag_sample_tick entry point at runtime by scanning
 * guest RAM for the unique 14-byte instruction prologue.
 * --------------------------------------------------------------------*/
#ifdef PROFILE_INSTR_HOOK
extern void (*umac_profile_instr_hook)(int pc);
#endif

static int      prof_enabled         = 0;
static int      prof_frames_target   = 0;
static int      prof_ticks_seen      = 0;
static uint32_t prof_sample_pc       = 0;      /* diag_sample_tick entry */
static uint32_t prof_delay_pc        = 0;      /* TRAP_DELAY PC (= end-of-work) */
static int      prof_scan_every      = 0;      /* scan countdown */
static uint8_t *prof_ram_base        = NULL;
static uint64_t prof_cum_cycles      = 0;      /* cycles before current execute */
static uint64_t prof_tick_start_cyc  = 0;      /* cycles at top-of-tick */
static int      prof_tick_start_mod  = -1;     /* mod at top-of-tick */
static int      prof_tick_open       = 0;      /* 1 when waiting for delay_pc */
static uint64_t prof_per_mod_sum[8]  = {0};
static uint32_t prof_per_mod_count[8]= {0};
static int      prof_done            = 0;

/* Intra-tick PC buffering — we record every Nth PC between top-of-tick
 * and delay_pc into a per-tick buffer. When the tick ends, if its
 * elapsed-cycles is above a "heavy" threshold, we dump the buffer to a
 * text file for post-processing. Only heavy ticks get logged, so the
 * output is tractable. */
#define PROF_INTRA_BUF_LEN      20000
#define PROF_INTRA_SKIP_MASK    0x1F   /* sample every 32nd instruction */
#define PROF_HEAVY_THRESHOLD    100000 /* Musashi cycles ~= 12.5 ms */
static uint32_t prof_intra_pc[PROF_INTRA_BUF_LEN];
static uint32_t prof_intra_n = 0;
static uint32_t prof_intra_count_in = 0;
static FILE *   prof_heavy_log = NULL;

/* Offset of `.short TRAP_DELAY` (= end-of-work marker) relative to the
 * diag_sample_tick entry within the assembled player.bin. Derived from
 * objdump of the build: diag_sample_tick at 0x374, TRAP_DELAY at
 * 0x1BC → TRAP_DELAY = diag_sample_pc - 0x1B8. Whenever the player is
 * rebuilt, confirm with:
 *   m68k-linux-gnu-objdump -D /tmp/player_fresh.elf | grep a03b | head
 */
#define PROF_DELAY_PC_OFFSET    (-0x1B8)

/* Unique 14-byte prologue of diag_sample_tick:
 *   movem.l %d0-%d2/%a0-%a1, -(%sp)    48 E7 E0 C0
 *   movea.l -92(%a5), %a0               20 6D FF A4
 *   move.l  #0x16a, %a1                 22 7C 00 00 01 6A
 */
static const uint8_t PROF_SAMPLE_SIG[14] = {
        0x48, 0xE7, 0xE0, 0xC0,
        0x20, 0x6D, 0xFF, 0xA4,
        0x22, 0x7C, 0x00, 0x00, 0x01, 0x6A,
};

static uint32_t prof_scan_ram_for_sample_pc(void)
{
        if (!prof_ram_base)
                return 0;
        size_t limit = (size_t)RAM_SIZE - sizeof(PROF_SAMPLE_SIG);
        for (size_t off = 0; off < limit; off++) {
                if (prof_ram_base[off] == PROF_SAMPLE_SIG[0] &&
                    !memcmp(prof_ram_base + off, PROF_SAMPLE_SIG,
                            sizeof(PROF_SAMPLE_SIG))) {
                        return (uint32_t)off;
                }
        }
        return 0;
}

static void prof_print_results(void)
{
        fprintf(stderr, "\n===== Bad Apple per-tick cycle profile =====\n");
        fprintf(stderr, "ticks_seen=%d  sample_pc=0x%06x\n",
                prof_ticks_seen, prof_sample_pc);
        for (int i = 0; i < 8; i++) {
                if (prof_per_mod_count[i] == 0)
                        continue;
                uint64_t avg = prof_per_mod_sum[i] / prof_per_mod_count[i];
                fprintf(stderr,
                        "  mod %d: samples=%u  total_cycles=%llu  avg=%llu\n",
                        i,
                        (unsigned)prof_per_mod_count[i],
                        (unsigned long long)prof_per_mod_sum[i],
                        (unsigned long long)avg);
        }
        fprintf(stderr, "=============================================\n");
        fflush(stderr);
}

#ifdef PROFILE_INSTR_HOOK
static void prof_hook(int pc)
{
        if (!prof_enabled || prof_done)
                return;

        if (prof_sample_pc == 0) {
                /* Throttle RAM scans to roughly once per 1M instructions so
                 * boot-up doesn't crawl. Once the player's code lands in the
                 * app heap the signature shows up and we latch it. */
                if (--prof_scan_every > 0)
                        return;
                prof_scan_every = 1000000;
                static int scan_attempt;
                prof_sample_pc = prof_scan_ram_for_sample_pc();
                if (prof_sample_pc) {
                        prof_delay_pc = prof_sample_pc + PROF_DELAY_PC_OFFSET;
                        fprintf(stderr,
                                "profile: latched sample_pc=0x%06x delay_pc=0x%06x after %d scans\n",
                                prof_sample_pc, prof_delay_pc, scan_attempt);
                } else if ((++scan_attempt % 50) == 0) {
                        fprintf(stderr, "profile: scan %d found no sig yet\n",
                                scan_attempt);
                }
                return;
        }

        if ((uint32_t)pc == prof_sample_pc) {
                /* Top-of-tick: remember when the WORK started and which
                 * frame_mod owns it. V_FRAME_MOD (word at A5-50) is read
                 * here because by the time we reach TRAP_DELAY the mod has
                 * already been incremented for the next tick. */
                prof_tick_start_cyc = prof_cum_cycles + (uint64_t)m68k_cycles_run();
                uint32_t a5 = m68k_get_reg(NULL, M68K_REG_A5) & 0xFFFFFF;
                int mod = -1;
                if (a5 >= 50) {
                        uint32_t off = (a5 - 50) % RAM_SIZE;
                        mod = (prof_ram_base[off] << 8) | prof_ram_base[off + 1];
                        if (mod < 0 || mod > 7)
                                mod = -1;
                }
                prof_tick_start_mod = mod;
                prof_tick_open = 1;
                /* Reset intra-tick PC buffer. */
                prof_intra_n = 0;
                prof_intra_count_in = 0;
                return;
        }

        if (prof_tick_open) {
                /* Sample PC every ~32 instructions into the intra-tick
                 * buffer. Cheap and bounded. */
                if ((prof_intra_count_in++ & PROF_INTRA_SKIP_MASK) == 0 &&
                    prof_intra_n < PROF_INTRA_BUF_LEN) {
                        prof_intra_pc[prof_intra_n++] = (uint32_t)pc;
                }
        }

        if ((uint32_t)pc == prof_delay_pc && prof_tick_open) {
                /* End-of-work: the TRAP_DELAY blocks until next VBL and is
                 * NOT measured. Cycles between top-of-tick and here are the
                 * actual work cost for this mod. */
                uint64_t now = prof_cum_cycles + (uint64_t)m68k_cycles_run();
                uint64_t delta = now - prof_tick_start_cyc;
                if (prof_tick_start_mod >= 0 && prof_tick_start_mod < 8) {
                        prof_per_mod_sum[prof_tick_start_mod] += delta;
                        prof_per_mod_count[prof_tick_start_mod]++;
                }
                /* If this tick was heavy, dump its PC trail. */
                if (delta > PROF_HEAVY_THRESHOLD && prof_heavy_log) {
                        fprintf(prof_heavy_log,
                                "HEAVY tick=%d mod=%d cycles=%llu pcs=%u\n",
                                prof_ticks_seen, prof_tick_start_mod,
                                (unsigned long long)delta, prof_intra_n);
                        for (uint32_t i = 0; i < prof_intra_n; i++) {
                                fprintf(prof_heavy_log, "  %06x\n",
                                        prof_intra_pc[i] & 0xFFFFFF);
                        }
                }
                prof_tick_open = 0;
                prof_ticks_seen++;
                if (prof_ticks_seen >= prof_frames_target * 6) {
                        prof_print_results();
                        if (prof_heavy_log) {
                                fclose(prof_heavy_log);
                                prof_heavy_log = NULL;
                        }
                        prof_done = 1;
                }
        }
}
#endif

static int parse_onoff(const char *value, int *out)
{
        if (!strcmp(value, "down") || !strcmp(value, "1") ||
            !strcmp(value, "on")) {
                *out = 1;
                return 0;
        }
        if (!strcmp(value, "up") || !strcmp(value, "0") ||
            !strcmp(value, "off")) {
                *out = 0;
                return 0;
        }
        return -1;
}

static int load_input_script(const char *path, struct input_action *actions,
                             size_t *count_out)
{
        FILE *fp = fopen(path, "r");
        char line[256];
        size_t count = 0;
        unsigned int lineno = 0;

        if (!fp) {
                perror("input script");
                return -1;
        }

        while (fgets(line, sizeof(line), fp)) {
                char *p = line;
                char *tok;
                char *end;
                unsigned long when_ms;
                lineno++;

                while (*p && isspace((unsigned char)*p))
                        p++;
                if (!*p || *p == '#')
                        continue;

                tok = strtok(p, " \t\r\n");
                if (!tok)
                        continue;
                when_ms = strtoul(tok, &end, 10);
                if (*end) {
                        fprintf(stderr, "input script %s:%u bad time '%s'\n",
                                path, lineno, tok);
                        fclose(fp);
                        return -1;
                }

                tok = strtok(NULL, " \t\r\n");
                if (!tok) {
                        fprintf(stderr, "input script %s:%u missing action\n",
                                path, lineno);
                        fclose(fp);
                        return -1;
                }

                if (count >= MAX_INPUT_ACTIONS) {
                        fprintf(stderr, "input script too large (max %u actions)\n",
                                MAX_INPUT_ACTIONS);
                        fclose(fp);
                        return -1;
                }

                actions[count].at_usec = (uint64_t)when_ms * 1000ull;
                if (!strcmp(tok, "move")) {
                        char *dx = strtok(NULL, " \t\r\n");
                        char *dy = strtok(NULL, " \t\r\n");

                        if (!dx || !dy) {
                                fprintf(stderr, "input script %s:%u move needs dx dy\n",
                                        path, lineno);
                                fclose(fp);
                                return -1;
                        }
                        actions[count].type = INPUT_ACT_MOVE;
                        actions[count].a = (int)strtol(dx, NULL, 0);
                        actions[count].b = (int)strtol(dy, NULL, 0);
                } else if (!strcmp(tok, "button")) {
                        char *state = strtok(NULL, " \t\r\n");
                        int down;

                        if (!state || parse_onoff(state, &down)) {
                                fprintf(stderr, "input script %s:%u button needs down/up\n",
                                        path, lineno);
                                fclose(fp);
                                return -1;
                        }
                        actions[count].type = INPUT_ACT_BUTTON;
                        actions[count].a = down;
                        actions[count].b = 0;
                } else if (!strcmp(tok, "key")) {
                        char *mac = strtok(NULL, " \t\r\n");
                        char *state = strtok(NULL, " \t\r\n");
                        int down;

                        if (!mac || !state || parse_onoff(state, &down)) {
                                fprintf(stderr, "input script %s:%u key needs <maccode> <down/up>\n",
                                        path, lineno);
                                fclose(fp);
                                return -1;
                        }
                        actions[count].type = INPUT_ACT_KEY;
                        actions[count].a = (int)strtol(mac, NULL, 0);
                        actions[count].b = down;
		} else if (!strcmp(tok, "launch")) {
			char *appname = strtok(NULL, "\r\n");
			while (appname && isspace((unsigned char)*appname)) appname++;
			if (!appname || !*appname) { fprintf(stderr, "launch needs appname\n"); fclose(fp); return -1; }
			actions[count].type = INPUT_ACT_LAUNCH;
			actions[count].a = (int)(uintptr_t)strdup(appname);
			actions[count].b = 0;
		} else if (!strcmp(tok, "moveto")) {
			char *sx = strtok(NULL, " \t\r\n");
			char *sy = strtok(NULL, " \t\r\n");
			if (!sx || !sy) { fprintf(stderr, "moveto needs x y\n"); fclose(fp); return -1; }
			actions[count].type = INPUT_ACT_MOVETO;
			actions[count].a = (int)strtol(sx, NULL, 0);
			actions[count].b = (int)strtol(sy, NULL, 0);
                } else {
                        fprintf(stderr, "input script %s:%u unknown action '%s'\n",
                                path, lineno, tok);
                        fclose(fp);
                        return -1;
                }
                count++;
        }

        fclose(fp);
        *count_out = count;
        return 0;
}

static int write_pbm(const char *path, uint8_t *fb_in)
{
        FILE *fp = fopen(path, "wb");

        if (!fp) {
            perror("pbm");
            return -1;
        }

        fprintf(fp, "P4\n%d %d\n", DISP_WIDTH, DISP_HEIGHT);
        fwrite(fb_in, 1, DISP_WIDTH * DISP_HEIGHT / 8, fp);
        fclose(fp);
        return 0;
}

/* Blit a 1bpp FB to a 32BPP RGBA output.  SDL2 doesn't appear to support
 * bitmap/1bpp textures, so expand.
 */
static void     copy_fb(uint32_t *fb_out, uint8_t *fb_in)
{
        // Output L-R, big-endian shorts, with bits in MSB-LSB order:
        for (int y = 0; y < DISP_HEIGHT; y++) {
                for (int x = 0; x < DISP_WIDTH; x += 16) {
                        uint8_t plo = fb_in[x/8 + (y * DISP_WIDTH/8) + 0];
                        uint8_t phi = fb_in[x/8 + (y * DISP_WIDTH/8) + 1];
                        for (int i = 0; i < 8; i++) {
                                *fb_out++ = (plo & (0x80 >> i)) ? 0 : 0xffffffff;
                        }
                        for (int i = 0; i < 8; i++) {
                                *fb_out++ = (phi & (0x80 >> i)) ? 0 : 0xffffffff;
                        }
                }
        }
}

/**********************************************************************/

/* The emulator core expects to be given ROM and RAM pointers,
 * with ROM already pre-patched.  So, load the file & use the
 * helper to patch it, then pass it in.
 *
 * In an embedded scenario the ROM is probably const and in flash,
 * and so ought to be pre-patched.
 */
int     main(int argc, char *argv[])
{
        void *ram_base;
        void *rom_base;
        void *disc_base;
        char *rom_filename = "rom.bin";
        char *rom_dump_filename = NULL;
        char *ram_filename = "ram.bin";
        char *disc_filename = NULL;
        int ofd;
        int ch;
        int opt_disassemble = 0;
        int opt_write = 0;
        int opt_headless = 0;
        const char *screenshot_path = NULL;
        const char *input_script_path = NULL;
        struct input_action input_actions[MAX_INPUT_ACTIONS];
        size_t input_action_count = 0;
        size_t input_action_next = 0;
        uint64_t max_runtime_usec = 0;
        struct unix_audio_config audio_cfg = {
                .wav_path = NULL,
                .lane_mode = UNIX_AUDIO_LANE_AUTO,
                .heartbeat_vsyncs = 60u,
        };
        struct unix_audio_ctx audio_ctx;

        ////////////////////////////////////////////////////////////////////////
        // Args

        while ((ch = getopt(argc, argv, "r:d:W:ihwHa:s:I:t:l:P:")) != -1) {
                switch (ch) {
                case 'r':
                        rom_filename = strdup(optarg);
                        break;

                case 'i':
                        opt_disassemble = 1;
                        break;

                case 'd':
                        disc_filename = strdup(optarg);
                        break;

                case 'w':
                        opt_write = 1;
                        break;

                case 'H':
                        opt_headless = 1;
                        break;

                case 'a':
                        audio_cfg.wav_path = strdup(optarg);
                        break;

                case 's':
                        screenshot_path = strdup(optarg);
                        break;

                case 'I':
                        input_script_path = strdup(optarg);
                        break;

                case 't':
                        max_runtime_usec = (uint64_t)strtoull(optarg, NULL, 10) * 1000000ull;
                        break;

                case 'l':
                        if (!strcmp(optarg, "auto"))
                                audio_cfg.lane_mode = UNIX_AUDIO_LANE_AUTO;
                        else if (!strcmp(optarg, "0"))
                                audio_cfg.lane_mode = UNIX_AUDIO_LANE_FIXED0;
                        else if (!strcmp(optarg, "1"))
                                audio_cfg.lane_mode = UNIX_AUDIO_LANE_FIXED1;
                        else {
                                fprintf(stderr, "Unknown lane mode: %s\n", optarg);
                                return 1;
                        }
                        break;

                case 'W':
                        rom_dump_filename = strdup(optarg);
                        break;

                case 'P':
                        prof_enabled = 1;
                        prof_frames_target = (int)strtol(optarg, NULL, 10);
                        if (prof_frames_target <= 0)
                                prof_frames_target = 60;
                        prof_scan_every = 1;
                        prof_heavy_log = fopen("/tmp/bad_apple_heavy_ticks.log", "w");
                        if (!prof_heavy_log)
                                fprintf(stderr, "profile: could not open heavy-ticks log\n");
                        fprintf(stderr, "profile: enabled, target=%d frames, heavy-log=/tmp/bad_apple_heavy_ticks.log\n",
                                prof_frames_target);
                        break;

                case 'h':
                default:
                        print_help(argv[0]);
                        return 1;
                }
        }

        if (input_script_path &&
            load_input_script(input_script_path, input_actions, &input_action_count))
                return 1;

        ////////////////////////////////////////////////////////////////////////
        // Load memories/discs

        printf("Opening ROM '%s'\n", rom_filename);
        ofd = open(rom_filename, O_RDONLY);
        if (ofd < 0) {
                perror("ROM");
                return 1;
        }

        struct stat sb;
        fstat(ofd, &sb);
        off_t _rom_size = sb.st_size;
        rom_base = mmap(0, _rom_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, ofd, 0);
        if (rom_base == MAP_FAILED) {
                printf("Can't mmap ROM!\n");
                return 1;
        }
        if (rom_patch(rom_base)) {
                printf("Failed to patch ROM\n");
                return 1;
        }
        if (rom_dump_filename) {
                int rfd = open(rom_dump_filename, O_CREAT | O_TRUNC | O_RDWR, 0655);
                if (rfd < 0) {
                        perror("ROM dump");
                        return 1;
                }
                ssize_t written = write(rfd, rom_base, _rom_size);
                if (written < 0) {
                        perror("ROM dump write");
                        return 1;
                }
                if (written < _rom_size) {
                        printf("*** WARNING: Short write to %s!\n",
                               rom_dump_filename);
                } else {
                        printf("Dumped ROM to %s\n", rom_dump_filename);
                }
                close(rfd);
        }

        /* Set up RAM, shared file map: */
        ofd = open(ram_filename, O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (ofd < 0) {
                perror("RAM");
                return 1;
        }
        if (ftruncate(ofd, RAM_SIZE)) {
                perror("RAM ftruncate");
                return 1;
        }
        ram_base = mmap(0, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, ofd, 0);
        if (ram_base == MAP_FAILED) {
                perror("RAM mmap");
                return 1;
        }
        printf("RAM mapped at %p\n", (void *)ram_base);

        disc_descr_t discs[DISC_NUM_DRIVES] = {0};

        if (disc_filename) {
                printf("Opening disc '%s'\n", disc_filename);
                // FIXME: >1 disc
                ofd = open(disc_filename, opt_write ? O_RDWR : O_RDONLY);
                if (ofd < 0) {
                        perror("Disc");
                        return 1;
                }

                fstat(ofd, &sb);
                size_t disc_size = sb.st_size;

                /* Discs are always _writable_ from the perspective of
                 * the Mac, but by default data is a MAP_PRIVATE copy
                 * and is not synchronised to the backing file.  If
                 * opt_write, we use MAP_SHARED and open the file RW,
                 * so writes persist to the disc image.
                 */
                disc_base = mmap(0, disc_size, PROT_READ | PROT_WRITE,
                                 opt_write ? MAP_SHARED : MAP_PRIVATE,
                                 ofd, 0);
                if (disc_base == MAP_FAILED) {
                        printf("Can't mmap disc!\n");
                        return 1;
                }
                printf("Disc mapped at %p, size %ld\n", (void *)disc_base, disc_size);

                discs[0].base = disc_base;
                discs[0].read_only = 0;         /* See above */
                discs[0].media_present = 1;
                discs[0].size = disc_size;
        }

        ////////////////////////////////////////////////////////////////////////
        // SDL/UI init

        SDL_Renderer *renderer = NULL;
        SDL_Texture *texture = NULL;
        SDL_Window *window = NULL;

        if (!opt_headless) {
                SDL_Init(SDL_INIT_VIDEO);
                window = SDL_CreateWindow("umac",
                                          SDL_WINDOWPOS_UNDEFINED,
                                          SDL_WINDOWPOS_UNDEFINED,
                                          DISP_WIDTH * DISP_SCALE,
                                          DISP_HEIGHT * DISP_SCALE,
                                          0);
                if (!window) {
                        perror("SDL window");
                        return 1;
                }
                /* For local manual testing, keep the host pointer in normal
                 * absolute mode instead of forcing a grabbed relative mouse.
                 * Scripted input still uses the explicit -I path. */
                SDL_SetWindowGrab(window, SDL_FALSE);
                SDL_SetRelativeMouseMode(SDL_FALSE);

                SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");

                renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
                if (!renderer)
                        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
                if (!renderer) {
                        perror("SDL renderer");
                        return 1;
                }

                texture = SDL_CreateTexture(renderer,
                                            SDL_PIXELFORMAT_RGBA32,
                                            SDL_TEXTUREACCESS_STREAMING,
                                            DISP_WIDTH,
                                            DISP_HEIGHT);
                if (!texture) {
                        perror("SDL texture");
                        return 1;
                }
        }

        ////////////////////////////////////////////////////////////////////////
        // Emulator init

        umac_init(ram_base, rom_base, discs);
        umac_opt_disassemble(opt_disassemble);
        unix_audio_init(&audio_ctx, &audio_cfg);

#ifdef PROFILE_INSTR_HOOK
        if (prof_enabled) {
                prof_ram_base = (uint8_t *)ram_base;
                umac_profile_instr_hook = prof_hook;
        }
#endif

        ////////////////////////////////////////////////////////////////////////
        // Main loop

        int done = 0;
        int mouse_button = 0;
        int last_sent_mouse_button = 0;
        uint64_t last_vsync = 0;
        uint64_t last_1hz = 0;
        uint64_t started_usec = 0;
        do {
                struct timeval tv_now;
                SDL_Event event;
                int mousex = 0;
                int mousey = 0;

                if (!opt_headless && SDL_PollEvent(&event)) {
                        switch (event.type) {
                        case SDL_QUIT:
                                done = 1;
                                break;

                        case SDL_KEYDOWN:
                        case SDL_KEYUP: {
                                int c = SDLScan2MacKeyCode(event.key.keysym.scancode);
                                c = (c << 1) | 1;
                                printf("Key 0x%x -> 0x%x\n", event.key.keysym.scancode, c);
                                if (c != MKC_None)
                                        umac_kbd_event(c, (event.type == SDL_KEYDOWN));
                        } break;

                        case SDL_MOUSEMOTION:
                                /* SDL reports motion in host window pixels,
                                 * but the guest framebuffer is displayed at
                                 * DISP_SCALE. Convert back to guest-pixel
                                 * deltas so drags and cursor motion track the
                                 * Mac desktop 1:1 visually. */
                                mousex = event.motion.xrel / DISP_SCALE;
                                mousey = -event.motion.yrel / DISP_SCALE;
                                break;

                        case SDL_MOUSEBUTTONDOWN:
                                mouse_button = 1;
                                break;

                        case SDL_MOUSEBUTTONUP:
                                mouse_button = 0;
                                break;
                        }
                }

                if (mousex || mousey || mouse_button != last_sent_mouse_button) {
                        umac_mouse(mousex, mousey, mouse_button);
                        last_sent_mouse_button = mouse_button;
                }

                done |= umac_loop();

#ifdef PROFILE_INSTR_HOOK
                if (prof_enabled) {
                        prof_cum_cycles += (uint64_t)m68k_cycles_run();
                        if (prof_done)
                                done = 1;
                }
#endif

                gettimeofday(&tv_now, NULL);
                uint64_t now_usec = (tv_now.tv_sec * 1000000) + tv_now.tv_usec;
                if (!started_usec)
                        started_usec = now_usec;

                if (max_runtime_usec && (now_usec - started_usec) >= max_runtime_usec)
                        done = 1;

                while (input_action_next < input_action_count &&
                       (now_usec - started_usec) >= input_actions[input_action_next].at_usec) {
                        struct input_action *act = &input_actions[input_action_next];

                        switch (act->type) {
                        case INPUT_ACT_MOVE:
                                umac_mouse(act->a, act->b, mouse_button);
                                break;
                        case INPUT_ACT_BUTTON:
                                mouse_button = act->a ? 1 : 0;
                                umac_mouse(0, 0, mouse_button);
                                last_sent_mouse_button = mouse_button;
                                break;
                        case INPUT_ACT_KEY:
                                umac_kbd_event(act->a, act->b ? 1 : 0);
                                break;
			case INPUT_ACT_MOVETO: {
				uint8_t *ram = ram_get_base();
				int cx = (int)(int16_t)READ_WORD(ram, 0x828+2);
				int cy = (int)(int16_t)READ_WORD(ram, 0x828);
				int dx = act->a - cx, dy = cy - act->b;
				while (dx || dy) {
					int sx = dx>30?30:dx<-30?-30:dx;
					int sy = dy>30?30:dy<-30?-30:dy;
					umac_mouse(sx, sy, mouse_button);
					umac_loop(); dx -= sx; dy -= sy;
				}
			} break;
			case INPUT_ACT_LAUNCH: {
				const uint64_t click_step_us = 16667;
				/* Simulate a Finder-friendly double-click at the current
				 * cursor position. The shorter earlier pulse often only
				 * selected the icon under load; this version settles the
				 * cursor first and keeps the press/release cadence closer
				 * to a real user double-click. */
				for (int i = 0; i < 4; i++) {
					umac_mouse(0, 0, 0);
					umac_loop();
				}
				umac_mouse(0, 0, 1);  /* first down */
				for (int j = 0; j < 2; j++) {
					umac_vsync_event();
					now_usec += click_step_us;
					unix_audio_vsync(&audio_ctx, now_usec);
					umac_loop();
				}
				umac_mouse(0, 0, 0);  /* first up */
				for (int j = 0; j < 10; j++) {
					umac_vsync_event();
					now_usec += click_step_us;
					unix_audio_vsync(&audio_ctx, now_usec);
					umac_loop();
				}
				umac_mouse(0, 0, 1);  /* second down */
				for (int j = 0; j < 2; j++) {
					umac_vsync_event();
					now_usec += click_step_us;
					unix_audio_vsync(&audio_ctx, now_usec);
					umac_loop();
				}
				umac_mouse(0, 0, 0);  /* second up */
				for (int j = 0; j < 4; j++) {
					umac_vsync_event();
					now_usec += click_step_us;
					unix_audio_vsync(&audio_ctx, now_usec);
					umac_loop();
				}
				fprintf(stderr, "LAUNCH: double-click injected\n");
				fflush(stderr);
			} break;
                        }
                        input_action_next++;
                }

                /* Passage of time: */
                if ((now_usec - last_vsync) >= 16667) {
                        umac_vsync_event();
                        unix_audio_vsync(&audio_ctx, now_usec);
                        last_vsync = now_usec;

                        /* SDL framebuffer blit at reduced rate — at
                         * 800x600 full 60 FPS rendering starves the
                         * 68K emulator of CPU time on the Pi. */
                        if (!opt_headless) {
                                static int render_skip = 0;
                                if (++render_skip >= 6) { /* ~10 FPS */
                                        render_skip = 0;
                                        copy_fb(framebuffer, ram_get_base() + umac_get_fb_offset());
                                        SDL_UpdateTexture(texture, NULL, framebuffer,
                                                          DISP_WIDTH * sizeof (Uint32));
                                        SDL_RenderCopy(renderer, texture, NULL, NULL);
                                        SDL_RenderPresent(renderer);
                                }
                        }
                }
                if ((now_usec - last_1hz) >= 1000000) {
                        umac_1hz_event();
			{
				extern volatile uint32_t debug_guest_pc;
				fprintf(stderr, "GUEST @ %.1fs pc=%08x\n",
					(now_usec - started_usec) / 1e6,
					(unsigned)debug_guest_pc);
			}
                        last_1hz = now_usec;
                }
        } while (!done);

        if (screenshot_path)
                write_pbm(screenshot_path, ram_get_base() + umac_get_fb_offset());
        unix_audio_close(&audio_ctx);
        return 0;
}
