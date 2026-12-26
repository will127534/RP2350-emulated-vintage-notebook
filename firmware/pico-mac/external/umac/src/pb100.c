/* PowerBook 100 for umac: built instead of main.c with -DUMAC_PB100.
 *
 * A 68HC000 machine like the Plus, but one that takes 8 MB as built: RAM from 0, the 256 KB ROM at 0x900000, so nothing has to
 * be moved (the reason for leaving the Plus). What is here was read out of the ROM itself
 * (checksum 96645F9C): the addresses, and the power manager's handshake from the ROM's own routine at 0x901B28.
 *
 *   0x000000  RAM (UMAC_MEMSIZE KB, 8192 at most)
 *   0x900000  ROM, 256 KB, repeated to 0x9FFFFF; at 0 too after a reset until the first instruction in the ROM proper
 *   0xF6xxxx  floppy chip (SWIM): nothing there
 *   0xF7xxxx  VIA, registers 0x200 apart (via.c)
 *   0xF8xxxx  diagnostic ROM slot: reads 0, so the 0x55AAAA55 test fails and the ROM goes on
 *   0xF9xxxx  SCSI chip: nothing answers
 *   0xFA8000  screen memory, 32 KB, 640 x 400, one bit a dot; built for 800 x 600: 64 KB from 0xFA0000, of which 60000 bytes
 *             are the picture. The last long word (0xFAFFFC) is where the ROM keeps the stack pointer during a sleep.
 *   0xFBxxxx  sound chip (ASC)
 *   0xFD0000  serial chip, read; 0xFD8000 write (scc.c)
 *   0xFExxxx  speed / idle register
 *
 * Power manager (the M50753 beside the 68000; here answered command by command, its own program is not run):
 *   VIA port A is the data bus, PB0 the 68000's request line, PB1 the manager's acknowledge, both low active; CB1 its
 *   interrupt. A byte to the manager: bus out, PB0 low, manager PB1 low, PB0 high, manager PB1 high. A byte from it: manager
 *   PB1 low with the byte on the bus, PB0 low, read, manager PB1 high, PB0 high. A command is: command, count, data; an answer
 *   (commands with bit 3 set): command, count, data.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>

#ifdef PICO
#include "pico.h"
#define FAST_FUNC(x)    __not_in_flash_func(x)
#else
#define FAST_FUNC(x)    x
#endif
#include "m68k.h"
#include "via.h"
#include "scc.h"
#include "pb100.h"
#include "disc.h"
#include "machw.h"
#include "umac.h"

uint8_t *_ram_base, *_rom_base;
uint8_t *pb_rom_low;                    /* where ROM offsets 0 - 0x1FFFF are read from: the ROM itself, or a copy */
static uint8_t *rom_low_copy;
void pb100_set_rom_low(uint8_t *copy_128k) { rom_low_copy = copy_128k; }       /* before pb100_init() */
int overlay = 1;
int guest_trap_patch_active;            /* 1: the hook below must see every instruction: a patched trap waits to be put back,
                                         * or pb_watch_vector is set */
volatile uint32_t debug_guest_pc, debug_guest_sr, debug_guest_a7;
int umac_speed_x16 = 8 * 16;
_Static_assert(PB_WIDTH * PB_HEIGHT / 8 <= PB_VRAM_SIZE - 4 && PB_VRAM_SIZE <= 128 * 512, "screen memory");
volatile uint8_t umac_fb_dirty[128];    /* screen memory written, in blocks of 512 bytes: the panel code copies only those */

/* The screen memory is the PB_VRAM_SIZE bytes (32 or 64 KB) that follow the Mac's RAM in the host's block (PSRAM on the notebook, where on-chip memory
 * has no room for it): whoever calls pb100_init() gives PB_RAM_SIZE + PB_VRAM_SIZE bytes. */
#if UMAC_FAST
struct umac_fast umac_fast;
#define RAMP            UMAC_RAM
#else
#define RAMP            _ram_base
#endif
#define vram            (RAMP + PB_RAM_SIZE)
static int trap_patch_pending;
static uint64_t slice_start_us;         /* the Mac's clock at the start of the run of instructions in hand */
int pb_watch_vector;                    /* debugging: when the processor enters this exception's handler, print how it got there */

/* The short paths (machw.h): plain RAM below these limits is read and written without a call. Nothing while the ROM lies
 * over address 0 after a reset; no short opcode fetch while the hook has to see every instruction. */
static void fast_update(void)
{
        guest_trap_patch_active = trap_patch_pending || pb_watch_vector;
#if UMAC_FAST
        unsigned int ram = overlay ? 0 : PB_RAM_SIZE - 3;
        umac_fast.rd = umac_fast.wr = ram;
        umac_fast.op = guest_trap_patch_active ? 0 : ram;
        m68k_set_fast_limits(umac_fast.rd, umac_fast.wr, umac_fast.op);
#endif
}

static uint64_t global_time_us;
static int sim_done;
static jmp_buf main_loop_jb;
int pb_trace;                           /* 1: power manager traffic, 2: device accesses too, on stderr */

void exit_error(char *fmt, ...);
#define LOG(l, ...)     do { if (pb_trace >= (l)) fprintf(stderr, __VA_ARGS__); } while (0)

uint8_t *pb100_vram(void) { return vram; }

/* ---- power manager ---------------------------------------------------------------------------------------------------- */

static struct {
        uint8_t req, ack;               /* PB0 as the 68000 drives it, PB1 as the manager drives it (1 = idle) */
        uint8_t cpu_out;                /* what the 68000 last put on the bus */
        uint8_t bus;                    /* what the manager puts on the bus, 0xff when it is not driving */
        int sending;                    /* an answer is going out */
        int answer_wait;                /* the answer starts after this many more looks at PB1: the 68000 first has to see
                                         * the acknowledge of its last byte go away (its wait at 0x901C6C gives up otherwise) */
        uint8_t in[300], out[300];
        int in_n, out_n, out_i;
        uint8_t int_flags;              /* answer to command 0x78 */
        uint8_t pram[256];
        uint8_t ram[256];               /* the manager's own memory, commands 0xE0 / 0xE8 */
        uint8_t contrast, brightness, sound, modem, power, contrast_set;
        uint8_t down;                   /* 0 running; the 68000's power is off: 1 asleep (memory kept, command 0x7F), 2 shut
                                         * down (command 0x7E). Any key brings it back, as on the real machine. */
        uint8_t going_down;             /* that state starts when the answer in hand has gone out */
        uint32_t seconds;
        /* ADB: the keyboard and the trackball hang on the manager, not on the 68000 */
        uint8_t adb_ans[12]; int adb_ans_n;     /* an answer waiting for command 0x28: command, flags, count, data; 0 = none */
        uint8_t adb_poll, adb_polling;          /* the Talk command the 68000 left running (flag 4), and whether one is */
} pm = { .req = 1, .ack = 1, .bus = 0xff };

/* ADB devices. A command byte is address << 4 | 0 reset, 1 flush, 8 + r listen register r, 12 + r talk register r.
 * The 68000 hands one to the manager with command 0x20 (ADB command, flags, count, data) and gets every answer by the
 * manager's interrupt (bit 0 of command 0x78) and command 0x28 (ADB command, flags, count, data). Flags in an answer:
 * 0x10 nobody answered, 0x08 another device wants service. Flag 0x04 in a command leaves the manager polling that Talk
 * command by itself. Read from the ROM's ADB code at 0x905614-0x9058EE. */
#define KEYQ 32
static struct {
        uint8_t kb_addr, ms_addr, kb_handler, ms_handler;
        uint8_t keys[KEYQ]; unsigned key_h, key_t;
        int dx, dy, button, button_sent;
} adb = { .kb_addr = 2, .ms_addr = 3, .kb_handler = 1, .ms_handler = 1 };

static int adb_kb_has(void) { return adb.key_h != adb.key_t; }
static int adb_ms_has(void) { return adb.dx || adb.dy || adb.button != adb.button_sent; }

static int adb_talk0(uint8_t addr, uint8_t *d)   /* register 0 of the device at addr: 2 bytes, or 0 if it has nothing to say */
{
        if (addr == adb.kb_addr && adb_kb_has()) {
                d[0] = adb.keys[adb.key_t++ % KEYQ];
                d[1] = adb_kb_has() ? adb.keys[adb.key_t++ % KEYQ] : 0xff;
                return 2;
        }
        if (addr == adb.ms_addr && adb_ms_has()) {
                int x = adb.dx < -63 ? -63 : adb.dx > 63 ? 63 : adb.dx, y = adb.dy < -63 ? -63 : adb.dy > 63 ? 63 : adb.dy;
                adb.dx -= x; adb.dy -= y; adb.button_sent = adb.button;
                d[0] = (uint8_t)((adb.button ? 0 : 0x80) | (y & 0x7f));
                d[1] = (uint8_t)(0x80 | (x & 0x7f));
                return 2;
        }
        return 0;
}

static void pm_interrupt(uint8_t flag);
static void adb_answer(uint8_t cmd, uint8_t flags, const uint8_t *d, int n)
{
        pm.adb_ans[0] = cmd; pm.adb_ans[1] = flags; pm.adb_ans[2] = (uint8_t)n;
        if (n) memcpy(pm.adb_ans + 3, d, n);
        pm.adb_ans_n = 3 + n;
        LOG(1, "ADB    -> %02x flags %02x n %d: %02x %02x\n", cmd, flags, n, n > 0 ? d[0] : 0, n > 1 ? d[1] : 0);
        pm_interrupt(0x01);
}

static void adb_command(uint8_t cmd, uint8_t flags, const uint8_t *d, int n)
{
        uint8_t addr = cmd >> 4, op = cmd & 0x0f, out[2];
        int kb = addr == adb.kb_addr, ms = addr == adb.ms_addr && !kb;

        pm.adb_polling = 0;
        if (flags & 0x04) {             /* left running: answered from adb_tick() when a device has something */
                pm.adb_poll = cmd; pm.adb_polling = 1;
                return;
        }
        if (op == 0) {                  /* reset: everything back to its own address */
                adb.kb_addr = 2; adb.ms_addr = 3; adb.key_h = adb.key_t = 0; adb.dx = adb.dy = 0;
                adb_answer(cmd, 0, NULL, 0);
        } else if (!kb && !ms) {
                adb_answer(cmd, 0x10, NULL, 0);
        } else if (op == 12) {          /* talk 0 */
                int k = adb_talk0(addr, out);
                adb_answer(cmd, k ? 0 : 0x10, out, k);
        } else if (op == 15) {          /* talk 3: address and kind */
                out[0] = 0x60 | addr; out[1] = kb ? adb.kb_handler : adb.ms_handler;
                adb_answer(cmd, 0, out, 2);
        } else if (op == 14 && kb) {    /* talk 2: modifier keys and lights, nothing held */
                out[0] = out[1] = 0xff;
                adb_answer(cmd, 0, out, 2);
        } else if (op >= 12) {
                adb_answer(cmd, 0x10, NULL, 0);
        } else {                        /* listen, flush */
                if (op == 11 && n >= 2 && (d[1] == 0xfe || d[1] == 0x00)) {     /* listen 3: move to another address */
                        if (kb) adb.kb_addr = d[0] & 0x0f; else adb.ms_addr = d[0] & 0x0f;
                }
                adb_answer(cmd, 0, NULL, 0);
        }
}

static void adb_tick(void)              /* the manager's own polling */
{
        uint8_t out[2];
        if (!pm.adb_polling || pm.adb_ans_n || !(adb_kb_has() || adb_ms_has()))
                return;
        int k = adb_talk0(pm.adb_poll >> 4, out);
        if (k) adb_answer(pm.adb_poll, 0x04, out, k);
        else { pm.adb_polling = 0; adb_answer(pm.adb_poll, 0x1c, NULL, 0); }    /* someone else: the 68000 asks round */
}

/* The lid (the notebook's Hall switch; the PowerBook 100 itself has none). Closing it stops the Mac where it is: no
 * instruction runs, its timers stand still, the host sees "asleep" (dark panel, resting core, keyboard light off), keys
 * and pointer are dropped. Opening it lets the Mac go on from the same instruction, with its clock put right: the
 * power manager's seconds went on counting, the Mac's own (Time, 0x20C) did not. A Mac that is already asleep or shut
 * down by its own doing is left alone: a key wakes that one, as before. */
static uint8_t lid_frozen;
static uint64_t frozen_us;              /* time that passed for the host while the lid was shut */
void pb100_lid(int closed)
{
        if (closed) {
                if (!pm.down)
                        lid_frozen = 1;
        } else if (lid_frozen) {
                lid_frozen = 0;
                RAMP[0x20c] = (uint8_t)(pm.seconds >> 24); RAMP[0x20d] = (uint8_t)(pm.seconds >> 16);
                RAMP[0x20e] = (uint8_t)(pm.seconds >> 8);  RAMP[0x20f] = (uint8_t)pm.seconds;
        }
}
void pb100_mouse(int dx, int dy, int button) { if (lid_frozen) return; adb.dx += dx; adb.dy += dy; adb.button = !!button; }
static void pm_power_on(void);
int pb100_power_state(void) { return pm.down ? pm.down : lid_frozen; }  /* 0 running, 1 asleep (or lid shut), 2 shut down */
void pb100_key(uint8_t code, int down)
{
        if (lid_frozen)                 /* nothing is typed through a shut lid */
                return;
        if (pm.down) {                  /* the key that wakes the machine is not typed */
                if (down) pm_power_on();
                return;
        }
        if (adb.key_h - adb.key_t < KEYQ) adb.keys[adb.key_h++ % KEYQ] = (uint8_t)((code & 0x7f) | (down ? 0 : 0x80));
}

struct pb100_battery pb100_battery = { .volts_byte = 0xb0, .charger = 1 };      /* what the battery commands report */

volatile uint32_t umac_rtc_guest_writes;        /* the Mac set its clock: the host may want to set its clock chip */

static void pm_reply(int n, ...)
{
        va_list ap;
        va_start(ap, n);
        pm.out[1] = n;
        for (int i = 0; i < n; i++)
                pm.out[2 + i] = (uint8_t)va_arg(ap, int);
        va_end(ap);
}

static void pm_interrupt(uint8_t flag)   /* 0x01 ADB, 0x02 battery, 0x04 the third line (handlers at 0x90403A) */
{
        pm.int_flags |= flag;           /* the line itself is pulled in pm_tick(), between two exchanges */
}

/* The manager's interrupt is CB1, and every exchange with the manager touches port B, which clears that flag in the VIA.
 * So the manager asks again for as long as command 0x78 has not fetched its reasons, but only while no exchange is going. */
static void pm_tick(void)
{
        if (pm.int_flags && pm.req && pm.ack && !pm.sending && !pm.answer_wait && !pm.in_n)
                via_irq_raise(0x10);
}

static void pm_execute(void)
{
        uint8_t cmd = pm.in[0], n = pm.in[1], *d = pm.in + 2;

        int quiet = cmd == 0x78 || cmd == 0x28 || cmd == 0x10 || cmd == 0x32 || cmd == 0x3a;      /* the everyday ones: level 2 */
        if (pb_trace >= 1 + quiet) {
                fprintf(stderr, "PM %02x n=%d:", cmd, n);
                for (int i = 0; i < n && i < 24; i++) fprintf(stderr, " %02x", d[i]);
                fprintf(stderr, "\n");
        }
        pm.out[0] = cmd;
        pm.out[1] = 0;
        switch (cmd) {
        case 0x10: pm.power = d[0] & 0x80 ? pm.power | (d[0] & 0x7f) : pm.power & ~d[0]; break;        /* power lines on / off */
        case 0x18: pm_reply(1, pm.power); break;
        case 0x20:                      /* ADB: command, flags, count, data */
                if (n >= 3) adb_command(d[0], d[1], d + 3, d[2] <= n - 3 ? d[2] : n - 3);
                break;
        case 0x21: pm.adb_polling = 0; break;   /* ADB off */
        case 0x28:                      /* the waiting ADB answer */
                if (!pm.adb_ans_n) { pm.adb_ans[0] = pm.adb_poll; pm.adb_ans[1] = 0x10; pm.adb_ans[2] = 0; pm.adb_ans_n = 3; }
                pm.out[1] = (uint8_t)pm.adb_ans_n; memcpy(pm.out + 2, pm.adb_ans, pm.adb_ans_n);
                pm.adb_ans_n = 0;
                break;
        case 0x30: pm.seconds = (uint32_t)d[0] << 24 | d[1] << 16 | d[2] << 8 | d[3]; umac_rtc_guest_writes++; break;
        case 0x38: pm_reply(4, pm.seconds >> 24, pm.seconds >> 16, pm.seconds >> 8, pm.seconds); break;
        /* the classic 20 bytes of parameter RAM are bytes 0x10-0x1F and 0x08-0x0B of the 256 */
        case 0x31: if (n >= 20) { memcpy(pm.pram + 0x10, d, 16); memcpy(pm.pram + 0x08, d + 16, 4); } break;
        case 0x39: pm.out[1] = 20; memcpy(pm.out + 2, pm.pram + 0x10, 16); memcpy(pm.out + 18, pm.pram + 0x08, 4); break;
        case 0x32: for (int i = 0; i < d[1] && i + 2 < n; i++) pm.pram[(uint8_t)(d[0] + i)] = d[2 + i]; break;
        case 0x3a: pm.out[1] = d[1]; for (int i = 0; i < d[1]; i++) pm.out[2 + i] = pm.pram[(uint8_t)(d[0] + i)]; break;
        case 0x40: pm.contrast = d[0]; pm.contrast_set = 1; break;
        case 0x48: pm_reply(1, pm.contrast); break;
        case 0x41: pm.brightness = d[0]; break;
        case 0x49: pm_reply(1, pm.brightness); break;
        case 0x50: pm.modem = d[0]; break;
        case 0x58: pm_reply(1, pm.modem); break;
        case 0x68: case 0x69:           /* battery: flags (bit 0 charger), voltage byte, temperature */
                pm_reply(3, pb100_battery.charger ? 1 : 0, pb100_battery.volts_byte, 0x80);
                break;
        case 0x78: pm_reply(1, pm.int_flags); pm.int_flags = 0; break;
        /* Sleep: the 68000 says 'MATT', gets 0x70 and then turns on the spot (0x9046BE) until its power goes. Waking is a
         * reset with the memory kept: the ROM finds 'SARA' at 0xCFC and goes on behind that loop (0x900084 -> 0x9046C0). */
        case 0x7f:
                if (n == 4 && !memcmp(d, "MATT", 4)) { pm_reply(1, 0x70); pm.going_down = 1; }
                else pm_reply(1, 0);
                break;
        case 0x7e: pm.down = 2; break;  /* power off */
        case 0x90: pm.sound = d[0]; break;
        case 0x98: pm_reply(1, pm.sound); break;
        case 0xe0:
                for (int i = 0; i + 2 < n; i++)
                        if ((uint8_t)(d[1] + i) < 0xe0) pm.ram[(uint8_t)(d[1] + i)] = d[2 + i];       /* the port pins stay as they are */
                break;
        case 0xe8: pm.out[1] = d[2]; for (int i = 0; i < d[2]; i++) pm.out[2 + i] = pm.ram[(uint8_t)(d[1] + i)]; break;
        default:
                fprintf(stderr, "PM command %02x (%d bytes) not known\n", cmd, n);
                if (cmd & 8) pm_reply(1, 0);
                break;
        }
        if (cmd & 8) {
                pm.out_n = 2 + pm.out[1]; pm.out_i = 0;
                pm.answer_wait = 2;
                if (pb_trace >= 1 + quiet) {
                        fprintf(stderr, "PM    ->");
                        for (int i = 0; i < pm.out_n && i < 26; i++) fprintf(stderr, " %02x", pm.out[i]);
                        fprintf(stderr, "\n");
                }
        }
}

static void pm_req(int level)           /* PB0 moved */
{
        if (level == pm.req)
                return;
        pm.req = level;
        LOG(3, "PM req %d (sending %d, in_n %d, out %02x, ack %d, bus %02x) pc %06x\n", level, pm.sending, pm.in_n, pm.cpu_out, pm.ack, pm.bus,
            (unsigned)m68k_get_reg(NULL, M68K_REG_PPC) & 0xffffff);
        if (!level) {                   /* request */
                if (pm.sending)
                        pm.ack = 1;                     /* the byte is on the bus already: taken */
                else {
                        if (pm.in_n < (int)sizeof pm.in) pm.in[pm.in_n++] = via_get_ora();
                        pm.ack = 0;
                }
        } else if (pm.sending) {
                if (++pm.out_i < pm.out_n) { pm.bus = pm.out[pm.out_i]; pm.ack = 0; }
                else {
                        pm.sending = 0; pm.bus = 0xff; pm.ack = 1; pm.in_n = 0;
                        if (pm.going_down) { pm.down = pm.going_down; pm.going_down = 0; }
                }
        } else {
                pm.ack = 1;
                if (pm.in_n >= 2 && pm.in_n >= 2 + pm.in[1]) { pm_execute(); pm.in_n = 0; }
        }
}

/* ---- VIA glue ------------------------------------------------------------------------------------------------------------ */

static void via_ra_changed(uint8_t val) { pm.cpu_out = val; }     /* only called on a change: the manager reads the latch itself */
static void via_rb_changed(uint8_t val) { pm_req(val & 1); }
static uint8_t via_ra_in(void) { return pm.bus; }
static uint8_t via_rb_in(void)
{
        uint8_t v = (uint8_t)(0xfd | (pm.ack ? 2 : 0));
        if (pm.answer_wait && !--pm.answer_wait) { pm.sending = 1; pm.bus = pm.out[0]; pm.ack = 0; }
        return v;
}
static void via_sr_tx(uint8_t data) { (void)data; }
static void via_irq_set(int status) { m68k_set_virq(1, status ? 1 : 0); }
static void irq2_update(void);
static void scc_irq_set(int status);

/* ---- sound chip (ASC, the first kind: version 0) ------------------------------------------------------------------------------
 * 0x000-0x7FF sample memory, 0x800.. registers: 0x801 mode (0 off, 1 FIFO, 2 four voices from wave tables), 0x802 bit 1 stereo,
 * 0x803 bit 7 empties the FIFOs, 0x804 status, 0x806 volume in the top three bits, 0x810 + 8 * voice: phase and step
 * (4 bytes each, 9.15 fixed point into a 512-byte table).
 * FIFO mode: a write anywhere in 0x000-0x3FF goes into FIFO A, 0x400-0x7FF into FIFO B, 1024 bytes each, played at 22.257 kHz.
 * Status: bit 0 A half empty, bit 1 A full, bits 2 and 3 the same for B; reading it clears the half-empty bits. The chip
 * interrupts (level 2, the serial chip's level) when a FIFO falls under half: the Sound Manager then sends the next 512 bytes.
 * The host fetches the sound one screen tick at a time (370 samples, as the Plus's sound buffer gave them): pb100_sound_frame(). */
#define ASC_FIFO        1024u
static struct {
        uint8_t reg[0x40];
        uint8_t mem[0x800];             /* wave tables; in FIFO mode the two FIFOs as rings */
        uint16_t rd[2], n[2];
        uint32_t phase[4];
        uint8_t irq;
        uint16_t plus_writes;           /* see pb100_sound_frame(): a Mac Plus sound buffer written into the chip's memory */
} asc;
static uint8_t scc_irq_line;
volatile uint32_t pb_asc_writes, pb_asc_irqs, pb_asc_underruns;         /* for the debugger and the test program */

static void irq2_update(void) { m68k_set_virq(2, scc_irq_line || asc.irq); }
static void asc_fifo_clear(void) { asc.rd[0] = asc.rd[1] = asc.n[0] = asc.n[1] = 0; asc.reg[4] = 0; asc.irq = 0; irq2_update(); }
static unsigned asc_status(void)
{
        return (asc.reg[4] & 5) | (asc.n[0] >= ASC_FIFO ? 2 : 0) | (asc.n[1] >= ASC_FIFO ? 8 : 0);
}
static unsigned asc_read(unsigned a)
{
        a &= 0xfff;
        if (a < 0x800) return (asc.reg[1] & 3) == 1 ? 0 : asc.mem[a];
        if (a >= 0x840) return 0;
        if (a == 0x800) return 0x00;    /* version */
        if (a == 0x804) {
                unsigned v = asc_status();
                asc.reg[4] &= (uint8_t)~5;
                if (asc.irq) { asc.irq = 0; irq2_update(); }
                return v;
        }
        return asc.reg[a - 0x800];
}
static void asc_write(unsigned a, unsigned v)
{
        a &= 0xfff;
        if (a < 0x800) {
                pb_asc_writes++;
                if ((asc.reg[1] & 3) == 1) {
                        unsigned f = a >> 10;
                        if (asc.n[f] < ASC_FIFO) { asc.mem[f * ASC_FIFO + (asc.rd[f] + asc.n[f]) % ASC_FIFO] = (uint8_t)v; asc.n[f]++; }
                } else {
                        asc.mem[a] = (uint8_t)v;
                        if (!(asc.reg[1] & 3) && a < 740 && !(a & 1) && asc.plus_writes < 0xffff) asc.plus_writes++;      /* only with the chip off: the boot chime's 120,000 table writes (mode 2) were taken for a Plus sound buffer and one tick of them played as a click when it ended (2026-12-25) */
                }
                return;
        }
        if (a >= 0x840) return;
        LOG(3, "ASC %03x <- %02x  t %u ms\n", a, v & 0xff, (unsigned)(slice_start_us / 1000u));
        if (a == 0x801 && (v & 3) != (asc.reg[1] & 3)) { asc.reg[1] = (uint8_t)v; asc_fifo_clear(); memset(asc.phase, 0, sizeof asc.phase); return; }
        if (a == 0x803 && (v & 0x80)) asc_fifo_clear();
        if (a == 0x804) return;
        asc.reg[a - 0x800] = (uint8_t)v;
        if (a >= 0x810 && a < 0x830 && ((a - 0x810) & 7) < 4) {         /* a voice's phase written */
                unsigned c = (a - 0x810) >> 3;
                const uint8_t *r = asc.reg + 0x10 + 8 * c;
                asc.phase[c] = (uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3];
        }
}

/* One screen tick of sound: n samples (370) in out, signed 16 bit. Returns 0 when the chip is silent (out is zeros then). */
static int asc_frame_raw(int16_t *out, unsigned n)
{
        unsigned mode = asc.reg[1] & 3, vol = asc.reg[6] >> 5;
        int any = 0;

        LOG(4, "ASC frame: mode %u vol %u step0 %02x%02x%02x%02x fifo %u t %u ms\n", mode, vol, asc.reg[0x14], asc.reg[0x15], asc.reg[0x16],
            asc.reg[0x17], asc.n[0], (unsigned)(slice_start_us / 1000u));

        if (pm.down) mode = 0;
        if (lid_frozen) return 0;
        if (mode == 1) {
                unsigned before = asc.n[0];
                for (unsigned i = 0; i < n; i++) {
                        int v = 0;
                        if (asc.n[0]) {
                                v = (int)asc.mem[asc.rd[0]] - 128;
                                asc.rd[0] = (asc.rd[0] + 1) % ASC_FIFO; asc.n[0]--;
                                any = 1;
                        }
                        if (asc.n[1]) { asc.rd[1] = (asc.rd[1] + 1) % ASC_FIFO; asc.n[1]--; }   /* one speaker: B keeps step only */
                        out[i] = (int16_t)(v * (int)vol * 36);
                }
                if (before && !asc.n[0]) pb_asc_underruns++;
                if (any && asc.n[0] < ASC_FIFO / 2) {                   /* under half: ask for more */
                        asc.reg[4] |= 5;
                        if (!asc.irq) { asc.irq = 1; pb_asc_irqs++; irq2_update(); }
                }
        } else if (mode == 2) {
                uint32_t step[4];
                for (unsigned c = 0; c < 4; c++) {
                        const uint8_t *r = asc.reg + 0x14 + 8 * c;
                        step[c] = (uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3];
                        any |= step[c] != 0;
                }
                /* The four voices are added as they stand in the tables and the sum is the 8-bit output: the ROM's square wave
                 * (0x92FDA8) puts 0x40 +- amplitude into two of them, and silence in a voice is 0, not 0x80. */
                for (unsigned i = 0; i < n; i++) {
                        int v = 0;
                        for (unsigned c = 0; c < 4; c++) {
                                asc.phase[c] += step[c];
                                v += asc.mem[c * 512 + ((asc.phase[c] >> 15) & 0x1ff)];
                        }
                        v = (v > 255 ? 255 : v) - 128;
                        out[i] = (int16_t)(any ? v * (int)vol * 36 : 0);
                }
        } else if (asc.plus_writes >= 300 && n == 370) {
                /* Not the chip's own doing, a help for programs written for the Mac Plus (the notebook's film player): they
                 * write the Plus's sound buffer, 370 samples in the high bytes of 370 words, every screen tick at the address
                 * in SoundBase (0x266). On this machine SoundBase is the sound chip, so with the chip off such a buffer lands
                 * in its sample memory, and is played from there at the Mac's volume setting (SdVolume, 0x260). */
                unsigned v7 = RAMP[0x260] & 7;
                for (unsigned i = 0; i < n; i++)
                        out[i] = (int16_t)(((int)asc.mem[2 * i] - 128) * (int)v7 * 36);
                any = v7 != 0;
        } else
                memset(out, 0, n * sizeof *out);
        asc.plus_writes = 0;
        return any;
}

/* The chip's output reaches the speaker through a capacitor: changes are heard, a level is not. It matters for the boot chime
 * (ROM 0x904A98, a plucked string): its filter halves the sum of two table bytes and rounds down, 30,000 times, so while the tone
 * dies away the tables' mean sinks from 0x20 to 7 and the sum of the four voices from 0x80 to 0x1C. Played as it stands that is a
 * tone on a ramp and, when the chip is switched off, a jump of 100 steps: a thump louder than the chime. So a high-pass of 28 Hz stands behind the chip. When the chip falls silent its last level is held and
 * dies away in the filter, and the next sound starts from its own first sample: no jump at either end. */
int pb100_sound_frame(int16_t *out, unsigned n)
{
        static int32_t x1, yq;          /* the last input; the output in 1/256 */
        static uint8_t run;             /* a sound, or its dying away, is in the filter */
        int any = asc_frame_raw(out, n);

        if (!any && !run) return 0;
        for (unsigned i = 0; i < n; i++) {
                int32_t x = any ? out[i] : x1, y;
                if (!run) { x1 = x; yq = 0; run = 1; }
                yq += (x - x1) * 256 - yq / 128;
                x1 = x;
                y = yq / 256;
                out[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
        }
        if (!any && yq > -512 && yq < 512) run = 0;
        return 1;
}

static void scc_irq_set(int status) { scc_irq_line = status ? 1 : 0; irq2_update(); }

/* ---- floppy chip: the ROM sets its mode at start and reads it back (0x90075C); no drive answers ----------------------------- */

static uint8_t iwm_mode;
static unsigned iwm_read(unsigned a)
{
        unsigned r = (a >> 9) & 0xf;
        return r == 14 ? iwm_mode : 0xff;       /* status: the mode in bits 0-4, bit 5 clear = no drive running */
}
static void iwm_write(unsigned a, unsigned v) { if (((a >> 9) & 0xf) == 15) iwm_mode = v & 0x1f; }

/* ---- memory -------------------------------------------------------------------------------------------------------------- */

/* The first half of the ROM may be read from a copy in faster memory (pb100_set_rom_low): measured on the Pi, 24 to 49 % of
 * all instructions come from ROM offsets below 0x10000 and up to 20 % from 0x10000-0x1FFFF, 5 % at most from the rest. */
#define ROM_AT(a)       (((a) & 0x20000 ? _rom_base : pb_rom_low)[(a) & (PB_ROM_SIZE - 1)])
#ifndef PICO
static uint32_t odd_count[256];         /* trace level 2 prints the first accesses of each 64 KB of device space */
#define ODD(a)          (odd_count[(a) >> 16]++ < 40)
#else
#define ODD(a)          0
#endif

/* The Mac measures short times with the VIA's timers (System 7.1 calibrates its microsecond clock that way at start and
 * divides by what it measured: with timers that only moved between two runs of the processor it measured 0). So the VIA is
 * brought up to the instruction being run before every access. */
static int in_slice;
static void via_sync(void)
{
        if (in_slice)
                via_tick(slice_start_us + ((uint64_t)m68k_cycles_run() * 16u) / (unsigned)umac_speed_x16);
}

static unsigned dev_read(unsigned a)
{
        unsigned v = 0;
        switch (a >> 16) {
        case 0xf7: via_sync(); v = via_read(a); break;
        case 0xfb: v = asc_read(a); break;
        case 0xfd: v = a < 0xfd8000 ? scc_read(a) : 0; break;
        case 0xf6: v = iwm_read(a); break;
        default: break;
        }
        if ((pb_trace >= 2 && (a >> 16) != 0xf7 && ODD(a)) || (pb_trace >= 5 && (a >> 16) == 0xfd))
                fprintf(stderr, "RD %06x -> %02x  pc %06x\n", a, v, (unsigned)m68k_get_reg(NULL, M68K_REG_PPC) & 0xffffff);
        return v;
}

static void dev_write(unsigned a, unsigned v)
{
        switch (a >> 16) {
        case 0xf7: via_sync(); via_write(a, v); return;
        case 0xf6: iwm_write(a, v); break;
        case 0xfb: asc_write(a, v); break;
        case 0xfd: if (a >= 0xfd8000) scc_write(a, v); break;
        default: break;
        }
        if ((pb_trace >= 2 && ODD(a)) || (pb_trace >= 5 && (a >> 16) == 0xfd))
                fprintf(stderr, "WR %06x <- %02x  pc %06x\n", a, v & 0xff, (unsigned)m68k_get_reg(NULL, M68K_REG_PPC) & 0xffffff);
}

/* Disks: umac's own driver (disc.c) in the place of the ROM's floppy driver, as on the Plus. The driver's code reaches the
 * emulator by writing its operation number to PV_SONY_ADDR, and keeps its variables at 0xADBE00; both lie in the PowerBook's
 * empty expansion ROM space. */
static const uint8_t sony_driver[] = {
#include "sonydrv.h"
};
#define PB_SONY_DRVR    0x2cc94         /* 'DRVR' ".Sony" in ROM 96645F9C: header 4F00 ... 05 ".Sony" */

/* Changes to the ROM's start-up, whatever the screen. Same form as the screen table below: tools read this one too.
 * 0x28e0: the ROM waits for the PowerBook's internal SCSI hard disk before it starts from anything else: it asks for
 * the drive every quarter second for up to 20 s (routine at 0x9028D2; the time comes from trap A07F selector 0, 20
 * where that gives nothing). This machine has no SCSI disk, so every start stood 17.5 s in that loop (measured on the
 * notebook 2026-12-23). The routine has its own way out for "do not wait"
 * (selector 2, bit 7): the branch that takes it is made unconditional. */
static const struct { uint32_t at; uint8_t n, old[4], new[4]; } pb_boot_patch[] = {
        { 0x028e0, 1, { 0x66 }, { 0x60 } },     /* bne.s -> bra.s: no wait for the internal SCSI disk */
};

#if PB_WIDTH == 800
/* The 800 x 600 screen in ROM 96645F9C: every place where the ROM has its 640 x 400 screen as a number (100 bytes a row for 80,
 * the screen from 0xFA0000 for 0xFA8000). Everything else in the ROM takes the screen from ScrnBase, ScreenRow, 0xC20, 0xC22 or
 * screenBits. One change a line, offset, length, old bytes, new bytes: tools can read this table from here. */
static const struct { uint32_t at; uint8_t n, old[4], new[4]; } pb_screen_patch[] = {
        { 0x002d2, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* screen base: fill at start (512-dot mode only) */
        { 0x002d8, 2, { 0x1f, 0x40 },            { 0x3a, 0x98 }             }, /* the same: long words to fill, 8000 -> 15000 */
        { 0x00838, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* ScrnBase (0x824) */
        { 0x00840, 4, { 0x00, 0x00, 0x80, 0x00 }, { 0x00, 0x01, 0x00, 0x00 } }, /* bytes of screen memory (0xC24), cleared before a sleep fails or power goes */
        { 0x00848, 2, { 0x02, 0x80 },            { 0x03, 0x20 }             }, /* screen width (0xC20): screenBits, pointer limits */
        { 0x0084e, 2, { 0x01, 0x90 },            { 0x02, 0x58 }             }, /* screen height (0xC22) */
        { 0x00866, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /* ScreenRow (0x106) */
        { 0x0206c, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* screen memory test, addressing */
        { 0x020e6, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* screen memory test, cells, up to 0xFB0000 */
        { 0x03542, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* failed start (sad Mac): base */
        { 0x03548, 2, { 0x01, 0x90 },            { 0x02, 0x58 }             }, /*   height */
        { 0x0354c, 2, { 0x02, 0x80 },            { 0x03, 0x20 }             }, /*   width */
        { 0x03550, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /*   bytes a row */
        { 0x03554, 4, { 0x00, 0x00, 0x7d, 0x00 }, { 0x00, 0x00, 0xea, 0x60 } }, /*   bytes to blacken */
        { 0x03624, 4, { 0x00, 0xfa, 0xb9, 0x56 }, { 0x00, 0xfa, 0x6e, 0xbc } }, /*   icon: row 183 byte 38 -> row 283 byte 48 */
        { 0x03632, 4, { 0x00, 0xfa, 0xbb, 0x37 }, { 0x00, 0xfa, 0x71, 0x15 } }, /*   face: row 189 byte 39 -> row 289 byte 49 */
        { 0x0364a, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /*   face: next row */
        { 0x03672, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /*   icon: next row */
        { 0x03684, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /*   icon: next row, second pass */
        { 0x097b2, 4, { 0x00, 0x50, 0x00, 0x78 }, { 0x00, 0x78, 0x01, 0x01 } }, /* disk switch box: top, left, moved to the middle of the wider screen */
        { 0x097ba, 4, { 0x00, 0x98, 0x01, 0x95 }, { 0x00, 0xc0, 0x02, 0x1e } }, /*   bottom, right (same size) */
        { 0x267e2, 2, { 0x70, 0x50 },            { 0x70, 0x64 }             }, /* pointer, taking it off the screen: next row (moveq) */
        { 0x268b4, 2, { 0x7a, 0x50 },            { 0x7a, 0x64 }             }, /* pointer, drawing it: bytes a row (moveq) */
        { 0x39106, 4, { 0x00, 0xfa, 0x80, 0x00 }, { 0x00, 0xfa, 0x00, 0x00 } }, /* SCSI disk mode: clear the screen */
        { 0x3910c, 2, { 0x1f, 0x40 },            { 0x3a, 0x98 }             }, /*   long words to clear */
        { 0x3912a, 4, { 0x00, 0xfa, 0xb5, 0x24 }, { 0x00, 0xfa, 0x68, 0xbe } }, /*   sign, place 1 of 16: row 170 byte 4 -> row 268 byte 14 */
        { 0x3912e, 4, { 0x00, 0xfa, 0xb5, 0x28 }, { 0x00, 0xfa, 0x68, 0xc2 } }, /*   sign, place 2 of 16: row 170 byte 8 -> row 268 byte 18 */
        { 0x39132, 4, { 0x00, 0xfa, 0xb5, 0x2c }, { 0x00, 0xfa, 0x68, 0xc6 } }, /*   sign, place 3 of 16: row 170 byte 12 -> row 268 byte 22 */
        { 0x39136, 4, { 0x00, 0xfa, 0xb5, 0x30 }, { 0x00, 0xfa, 0x68, 0xca } }, /*   sign, place 4 of 16: row 170 byte 16 -> row 268 byte 26 */
        { 0x3913a, 4, { 0x00, 0xfa, 0xb5, 0x34 }, { 0x00, 0xfa, 0x68, 0xce } }, /*   sign, place 5 of 16: row 170 byte 20 -> row 268 byte 30 */
        { 0x3913e, 4, { 0x00, 0xfa, 0xb5, 0x38 }, { 0x00, 0xfa, 0x68, 0xd2 } }, /*   sign, place 6 of 16: row 170 byte 24 -> row 268 byte 34 */
        { 0x39142, 4, { 0x00, 0xfa, 0xb5, 0x3c }, { 0x00, 0xfa, 0x68, 0xd6 } }, /*   sign, place 7 of 16: row 170 byte 28 -> row 268 byte 38 */
        { 0x39146, 4, { 0x00, 0xfa, 0xb5, 0x40 }, { 0x00, 0xfa, 0x68, 0xda } }, /*   sign, place 8 of 16: row 170 byte 32 -> row 268 byte 42 */
        { 0x3914a, 4, { 0x00, 0xfa, 0xb5, 0x44 }, { 0x00, 0xfa, 0x68, 0xde } }, /*   sign, place 9 of 16: row 170 byte 36 -> row 268 byte 46 */
        { 0x3914e, 4, { 0x00, 0xfa, 0xb5, 0x48 }, { 0x00, 0xfa, 0x68, 0xe2 } }, /*   sign, place 10 of 16: row 170 byte 40 -> row 268 byte 50 */
        { 0x39152, 4, { 0x00, 0xfa, 0xb5, 0x4c }, { 0x00, 0xfa, 0x68, 0xe6 } }, /*   sign, place 11 of 16: row 170 byte 44 -> row 268 byte 54 */
        { 0x39156, 4, { 0x00, 0xfa, 0xb5, 0x50 }, { 0x00, 0xfa, 0x68, 0xea } }, /*   sign, place 12 of 16: row 170 byte 48 -> row 268 byte 58 */
        { 0x3915a, 4, { 0x00, 0xfa, 0xb5, 0x54 }, { 0x00, 0xfa, 0x68, 0xee } }, /*   sign, place 13 of 16: row 170 byte 52 -> row 268 byte 62 */
        { 0x3915e, 4, { 0x00, 0xfa, 0xb5, 0x58 }, { 0x00, 0xfa, 0x68, 0xf2 } }, /*   sign, place 14 of 16: row 170 byte 56 -> row 268 byte 66 */
        { 0x39162, 4, { 0x00, 0xfa, 0xb5, 0x5c }, { 0x00, 0xfa, 0x68, 0xf6 } }, /*   sign, place 15 of 16: row 170 byte 60 -> row 268 byte 70 */
        { 0x39166, 4, { 0x00, 0xfa, 0xb5, 0x60 }, { 0x00, 0xfa, 0x68, 0xfa } }, /*   sign, place 16 of 16: row 170 byte 64 -> row 268 byte 74 */
        { 0x39174, 2, { 0x00, 0x4c },            { 0x00, 0x60 }             }, /*   sign: rest of a row (bytes a row - 4) */
        { 0x39786, 2, { 0x00, 0x4c },            { 0x00, 0x60 }             }, /*   sign, wiping it: rest of a row */
        { 0x3979e, 2, { 0x08, 0x22 },            { 0x0a, 0x2a }             }, /*   the SCSI number in the sign: 26 rows + 2 bytes */
        { 0x397a6, 2, { 0x00, 0x50 },            { 0x00, 0x64 }             }, /*   number: next row */
};
#endif

void pb100_rom_patch(uint8_t *rom)
{
        uint32_t sum = 0;

        for (unsigned i = 0; i < sizeof pb_boot_patch / sizeof pb_boot_patch[0]; i++)
                if (!memcmp(rom + pb_boot_patch[i].at, pb_boot_patch[i].old, pb_boot_patch[i].n))
                        memcpy(rom + pb_boot_patch[i].at, pb_boot_patch[i].new, pb_boot_patch[i].n);
#if PB_WIDTH == 800
        const unsigned patches = sizeof pb_screen_patch / sizeof pb_screen_patch[0];
        for (unsigned i = 0; i < patches; i++)  /* all or nothing: another ROM is left alone */
                if (memcmp(rom + pb_screen_patch[i].at, pb_screen_patch[i].old, pb_screen_patch[i].n)) {
                        printf("pb100: ROM differs at %05x, no 800x600\n", (unsigned)pb_screen_patch[i].at);
                        return;
                }
        for (unsigned i = 0; i < patches; i++)
                memcpy(rom + pb_screen_patch[i].at, pb_screen_patch[i].new, pb_screen_patch[i].n);
#endif
        memcpy(rom + PB_SONY_DRVR, sony_driver, sizeof(sony_driver));
        rom[PB_SONY_DRVR + sizeof(sony_driver) - 4] = (uint8_t)(PV_SONY_ADDR >> 24);
        rom[PB_SONY_DRVR + sizeof(sony_driver) - 3] = (uint8_t)(PV_SONY_ADDR >> 16);
        rom[PB_SONY_DRVR + sizeof(sony_driver) - 2] = (uint8_t)(PV_SONY_ADDR >> 8);
        rom[PB_SONY_DRVR + sizeof(sony_driver) - 1] = (uint8_t)PV_SONY_ADDR;
        for (unsigned i = 4; i < PB_ROM_SIZE; i += 2)   /* the ROM tests its checksum at start: make it right again */
                sum += rom[i] << 8 | rom[i + 1];
        rom[0] = sum >> 24; rom[1] = sum >> 16; rom[2] = sum >> 8; rom[3] = sum;
}

static uint32_t eject_mask;
void umac_disc_ejected(int drive_index) { if (drive_index >= 0 && drive_index < 32) eject_mask |= 1u << drive_index; }
uint32_t umac_disc_consume_eject_mask(void) { uint32_t m = eject_mask; eject_mask = 0; return m; }

/* Everything that is not RAM, ROM or screen: the driver's pseudo memory and the chips */
static unsigned int slow_read_byte(unsigned int a)
{
        uint32_t pv;
        if (a >= 0xf00000) return dev_read(a);
        if (a >= 0xadbe00 && a < 0xadbf00 && disc_pseudo_addr_read(a, 1, &pv)) return pv & 0xff;
        return 0;
}
static void slow_write_byte(unsigned int a, unsigned int v)
{
        if (a >= 0xf00000) { dev_write(a, v & 0xff); return; }
        if (a == PV_SONY_ADDR) { if (disc_pv_hook(v & 0xff)) exit_error("disk driver call %02x failed", v & 0xff); return; }
        if (a >= 0xadbe00 && a < 0xadbf00) disc_pseudo_addr_write(a, 1, v & 0xff);
}

#define IN_ROM(a)       (((a) & 0xf00000) == PB_ROM_ADDR)
#define IN_VRAM(a)      ((a) - PB_VRAM_ADDR < PB_VRAM_SIZE)
#define RAM_NOW(a)      ((a) < PB_RAM_SIZE && !(overlay && (a) < PB_ROM_SIZE))

static __attribute__((noinline)) unsigned int FAST_FUNC(read_byte_far)(unsigned int a)
{
        a &= 0xffffff;
        if (RAM_NOW(a)) return RAMP[a];
        if (IN_ROM(a) || a < PB_ROM_SIZE) return ROM_AT(a);
        if (IN_VRAM(a)) return vram[a - PB_VRAM_ADDR];
        return slow_read_byte(a);
}
static __attribute__((noinline)) unsigned int FAST_FUNC(read_word_far)(unsigned int a)
{
        a &= 0xffffff;
        if (RAM_NOW(a)) return mem_rd16(RAMP + a);
        if (IN_ROM(a) || a < PB_ROM_SIZE) return ROM_AT(a) << 8 | ROM_AT(a + 1);
        if (IN_VRAM(a)) return mem_rd16(vram + (a - PB_VRAM_ADDR));
        return slow_read_byte(a) << 8 | slow_read_byte(a + 1);
}
static __attribute__((noinline)) unsigned int FAST_FUNC(read_long_far)(unsigned int a)
{
        a &= 0xffffff;
        if (RAM_NOW(a)) return mem_rd32(RAMP + a);
        if (IN_VRAM(a)) return mem_rd32(vram + (a - PB_VRAM_ADDR));
        return read_word_far(a) << 16 | read_word_far(a + 2);
}
static __attribute__((noinline)) void FAST_FUNC(write_byte_far)(unsigned int a, unsigned int v)
{
        a &= 0xffffff;
        if (a < PB_RAM_SIZE) { RAMP[a] = (uint8_t)v; return; }
        if (IN_VRAM(a)) { a -= PB_VRAM_ADDR; vram[a] = (uint8_t)v; umac_fb_dirty[a >> 9] = 1; return; }
        slow_write_byte(a, v);
}
static __attribute__((noinline)) void FAST_FUNC(write_word_far)(unsigned int a, unsigned int v)
{
        a &= 0xffffff;
        if (a < PB_RAM_SIZE) { mem_wr16(RAMP + a, v); return; }
        if (IN_VRAM(a)) { a -= PB_VRAM_ADDR; mem_wr16(vram + a, v); umac_fb_dirty[a >> 9] = 1; return; }
        slow_write_byte(a, v >> 8); slow_write_byte(a + 1, v);
}
static __attribute__((noinline)) void FAST_FUNC(write_long_far)(unsigned int a, unsigned int v)
{
        a &= 0xffffff;
        if (a < PB_RAM_SIZE) { mem_wr32(RAMP + a, v); return; }
        if (IN_VRAM(a)) { a -= PB_VRAM_ADDR; mem_wr32(vram + a, v); umac_fb_dirty[a >> 9] = 1; umac_fb_dirty[(a + 3) >> 9 & 127] = 1; return; }
        write_word_far(a, v >> 16); write_word_far(a + 2, v);
}

#if UMAC_FAST
#define NEAR_RD(a)      (__builtin_expect((a) < umac_fast.rd, 1))
#define NEAR_WR(a)      (__builtin_expect((a) < umac_fast.wr, 1))
#else
#define NEAR_RD(a)      0
#define NEAR_WR(a)      0
#endif
unsigned int FAST_FUNC(cpu_read_byte)(unsigned int a) { if (NEAR_RD(a)) return RAMP[a]; return read_byte_far(a); }
unsigned int FAST_FUNC(cpu_read_word)(unsigned int a) { if (NEAR_RD(a)) return mem_rd16(RAMP + a); return read_word_far(a); }
unsigned int FAST_FUNC(cpu_read_long)(unsigned int a) { if (NEAR_RD(a)) return mem_rd32(RAMP + a); return read_long_far(a); }
void FAST_FUNC(cpu_write_byte)(unsigned int a, unsigned int v) { if (NEAR_WR(a)) { RAMP[a] = (uint8_t)v; return; } write_byte_far(a, v); }
void FAST_FUNC(cpu_write_word)(unsigned int a, unsigned int v) { if (NEAR_WR(a)) { mem_wr16(RAMP + a, v); return; } write_word_far(a, v); }
void FAST_FUNC(cpu_write_long)(unsigned int a, unsigned int v) { if (NEAR_WR(a)) { mem_wr32(RAMP + a, v); return; } write_long_far(a, v); }
unsigned int cpu_read_word_dasm(unsigned int a) { return read_word_far(a); }
unsigned int cpu_read_long_dasm(unsigned int a) { return read_long_far(a); }

static unsigned int FAST_FUNC(read_instr)(unsigned int a)
{
        a &= 0xfffffe;
        if (IN_ROM(a)) {
                if (overlay) { overlay = 0; fast_update(); }    /* running in the ROM proper: RAM is at 0 from here on */
                return ROM_AT(a) << 8 | ROM_AT(a + 1);
        }
        return read_word_far(a);
}
unsigned int (*cpu_read_instr)(unsigned int address) = read_instr;

/* ---- CPU callbacks ---------------------------------------------------------------------------------------------------------- */

void cpu_pulse_reset(void) { via_reset(); scc_reset(); }
int cpu_irq_ack(int level) { (void)level; return M68K_INT_ACK_AUTOVECTOR; }
void cpu_set_fc(unsigned int fc) { (void)fc; }

/* A system call ($Axxx) the emulator answers itself runs once as a NOP: the word is put back before the next instruction.
 * $AFF1 is the notebook's settings service (pico-mac src/settings_service.c). */
static uint32_t trap_patch_pc;
static uint16_t trap_patch_opcode;
volatile uint32_t pb_syserror_code, pb_syserror_pc, pb_syserror_count;  /* the Mac's last system error, for the debugger */

static void trap_patch_restore(void)
{
        if (!trap_patch_pending)
                return;
        mem_wr16(RAMP + trap_patch_pc, trap_patch_opcode);
        trap_patch_pending = 0;
        fast_update();
}
static void trap_run_as_nop(uint32_t pc, uint16_t opcode)
{
        pc &= 0xfffffe;
        if (pc >= PB_RAM_SIZE)
                return;
        trap_patch_restore();
        mem_wr16(RAMP + pc, 0x4e71);
        trap_patch_pc = pc; trap_patch_opcode = opcode; trap_patch_pending = 1;
        fast_update();
}
void __attribute__((weak)) umac_service_call(void) { m68k_set_reg(M68K_REG_D0, 0xffffffffu); }

uint32_t pb_pc_hist[5];                 /* pb_watch_vector = -1: instructions run from each quarter of the ROM, and from RAM */
#define TRACE_N 64
static uint32_t trace_pc[TRACE_N];
static unsigned trace_i;
void pb100_dump_trace(FILE *f);
void FAST_FUNC(cpu_instr_callback)(int pc)
{
        unsigned int opcode;

        trap_patch_restore();
        opcode = cpu_read_instr(pc);
        if ((opcode & 0xf000) == 0xa000) {
                if (opcode == 0xaff1) { umac_service_call(); trap_run_as_nop((uint32_t)pc, opcode); }
                else if (opcode == 0xa9c9) {
                        pb_syserror_code = m68k_get_reg(NULL, M68K_REG_D0) & 0xffff; pb_syserror_pc = (uint32_t)pc; pb_syserror_count++;
                }
        }
        if (pb_watch_vector < 0) {      /* profile: where the instructions come from, by 64 KB of ROM, and RAM */
                unsigned a = (unsigned)pc & 0xffffff;
                pb_pc_hist[(a & 0xf00000) == PB_ROM_ADDR ? (a >> 16) & 3 : 4]++;
        } else if (pb_watch_vector) {
                static int shown;
                if (shown < 3 && !overlay) {
                        uint32_t h = mem_rd32(RAMP + pb_watch_vector * 4);
                        if (((uint32_t)pc & 0xffffff) == (h & 0xffffff) && h) {
                                shown++;
                                fprintf(stderr, "exception %d taken:\n", pb_watch_vector);
                                pb100_dump_trace(stderr);
                                uint32_t sp = m68k_get_reg(NULL, M68K_REG_SP);
                                fprintf(stderr, "stack:");
                                for (int i = 0; i < 16; i += 2) fprintf(stderr, " %04x", cpu_read_word(sp + i));
                                fprintf(stderr, "\n");
                        }
                }
                trace_pc[trace_i++ % TRACE_N] = pc;
        }
}

void cpu_guest_exception_notify(unsigned int vector, unsigned int pc, unsigned int opcode)
{
        static int n;
        if (vector >= 24 && vector < 48)                /* interrupts and traps are the Mac's daily business */
                return;
        if (vector == 10)                               /* A-line: the Toolbox */
                return;
        if (n++ < 40)
                fprintf(stderr, "EXC vector %u pc %06x opcode %04x sp %06x\n", vector, pc & 0xffffff, opcode,
                        (unsigned)m68k_get_reg(NULL, M68K_REG_SP) & 0xffffff);
}

void exit_error(char *fmt, ...)
{
        va_list ap;
        va_start(ap, fmt);
        vfprintf(stderr, fmt, ap);
        va_end(ap);
        fprintf(stderr, "\n");
        sim_done = 1;
        longjmp(main_loop_jb, 1);
}

/* ---- the machine ------------------------------------------------------------------------------------------------------------ */

static struct umac_serial serial_cb;
void umac_set_serial(const struct umac_serial *sr) { serial_cb = *sr; }         /* the modem port (serial chip, channel A): before the init */

int pb100_init(void *ram_base, void *rom_base, disc_descr_t discs[DISC_NUM_DRIVES])
{
        _ram_base = ram_base;
        _rom_base = rom_base;
        pb_rom_low = rom_low_copy ? rom_low_copy : _rom_base;
#if UMAC_FAST
        if ((uint8_t *)ram_base != UMAC_RAM) {
                printf("pb100: RAM at %p, built for %p\n", ram_base, (void *)UMAC_RAM);
                for (;;)
                        ;
        }
#endif
        overlay = 1;
        fast_update();
        /* The manager's memory at 0xE0-0xEF is its port pins. The ROM reads two of them at start (0x93980E, 0x939884):
         * 0xEE bit 5 low means the SCSI disk mode cable is in (it then shows the SCSI sign and waits), 0xE2 bits 7 and 0 low
         * are two more "something is attached" lines. All high: an ordinary start. */
        memset(pm.ram + 0xe0, 0xff, 16);
        /* The ROM tests all of its memory at a cold start (routine 0x901D2A, called from 0x9000BC and 0x9000C6): 6 s of
         * every start on the notebook for 8 MB. It leaves that out when it finds its warm-start mark 'WLSC' at 0xCFC
         * (0x9000AE), as after a Restart from the Special menu. The host hands over memory it has cleared and checked
         * itself, so the mark is set for the first start too. */
        memcpy(RAMP + 0xcfc, "WLSC", 4);
        m68k_init();
        m68k_set_cpu_type(M68K_CPU_TYPE_68000);
        struct via_cb vcb = { .ra_change = via_ra_changed, .rb_change = via_rb_changed, .ra_in = via_ra_in, .rb_in = via_rb_in,
                              .sr_tx = via_sr_tx, .irq_set = via_irq_set };
        via_init(&vcb);
        struct scc_cb scb = { .irq_set = scc_irq_set, .tx_space = serial_cb.tx_space, .tx = serial_cb.tx,
                              .rx_avail = serial_cb.rx_avail, .rx = serial_cb.rx };
        scc_init(&scb);
        disc_init(discs);
        m68k_pulse_reset();
        return 0;
}

void pb100_set_seconds(uint32_t mac_seconds) { pm.seconds = mac_seconds; }     /* seconds since 1904, local time */
void pb100_vsync_event(void) { via_irq_raise(0x02); }           /* CA1: 60.15 Hz */
void pb100_1hz_event(void) { pm.seconds++; via_irq_raise(0x01); }  /* CA2: the manager's one-second line */
uint64_t pb100_time_us(void) { return global_time_us; }

int pb100_loop(void)
{
        uint32_t us;

        setjmp(main_loop_jb);
        if (sim_done)
                return 1;
        debug_guest_pc = m68k_get_reg(NULL, M68K_REG_PC);
        debug_guest_sr = m68k_get_reg(NULL, M68K_REG_SR);
        debug_guest_a7 = m68k_get_reg(NULL, M68K_REG_A7);
        us = via_next_event_us(5000);
        if (!us)
                us = 1;
        if (lid_frozen) {               /* lid shut: the Mac's own time stands still, the host's goes on */
                frozen_us += us;
                return sim_done;
        }
        if (pm.down) {                  /* no power on the 68000: only time passes */
                global_time_us += us;
                return sim_done;
        }
        slice_start_us = global_time_us;
        in_slice = 1;
        m68k_execute((us * (uint32_t)umac_speed_x16) >> 4);
        in_slice = 0;
        global_time_us += us;
        via_tick(global_time_us);
        adb_tick();
        pm_tick();
        disc_poll();
        scc_poll();
        return sim_done;
}

void pb100_dump_trace(FILE *f)
{
        fprintf(f, "last PCs:");
        for (unsigned i = 0; i < TRACE_N; i++)
                fprintf(f, " %06x", (unsigned)trace_pc[(trace_i + i) % TRACE_N] & 0xffffff);
        fprintf(f, "\n");
        for (int i = 0; i < 8; i++) fprintf(f, "D%d %08x ", i, (unsigned)m68k_get_reg(NULL, M68K_REG_D0 + i));
        fprintf(f, "\n");
        for (int i = 0; i < 8; i++) fprintf(f, "A%d %08x ", i, (unsigned)m68k_get_reg(NULL, M68K_REG_A0 + i));
        fprintf(f, "\nPC %08x SR %04x\n", (unsigned)m68k_get_reg(NULL, M68K_REG_PC), (unsigned)m68k_get_reg(NULL, M68K_REG_SR));
}

/* The power manager gives the 68000 its power back: a hardware reset. After a sleep the Mac's memory is as it was. */
static void pm_power_on(void)
{
        /* The manager itself was never off: what it was told about the keyboard and trackball (their addresses, the Talk
         * command left running) stands, and the Mac does not say it again after a sleep. Only the exchange in hand is gone. */
        pm.down = pm.going_down = 0;
        pm.sending = 0; pm.answer_wait = 0; pm.in_n = 0; pm.req = 1; pm.ack = 1; pm.bus = 0xff;
        pm.int_flags = 0; pm.adb_ans_n = 0;
        adb.key_h = adb.key_t = 0; adb.dx = adb.dy = 0;
        via_reset();
        scc_reset();
        overlay = 1;
        fast_update();
        m68k_pulse_reset();
}

/* ---- the names the notebook firmware knows the emulator by (umac.h), so it can be built with either machine ----------------- */

int      umac_init(void *ram_base, void *rom_base, disc_descr_t discs[DISC_NUM_DRIVES]) { return pb100_init(ram_base, rom_base, discs); }
int      umac_loop(void) { return pb100_loop(); }
uint64_t umac_get_global_time_us(void) { return global_time_us + frozen_us; }       /* for the host's pacing */
void     umac_reset(void) { overlay = 1; fast_update(); m68k_pulse_reset(); }
int      umac_ram_test_done(void) { return pm.contrast_set; }   /* the ROM turns the screen on after its tests */
void     umac_opt_disassemble(int enable) { (void)enable; }
void     umac_mouse(int deltax, int deltay, int button) { pb100_mouse(deltax, -deltay, button); }     /* the Plus counted up as positive */
void     umac_get_sound_state(int *enabled, int *page2, uint8_t *volume) { if (enabled) *enabled = 0; if (page2) *page2 = 0; if (volume) *volume = 0; }
void     umac_rtc_set_seconds(uint32_t mac_seconds) { pm.seconds = mac_seconds; }
uint32_t umac_rtc_get_seconds(void) { return pm.seconds; }
void     umac_rtc_tick(void) { pm.seconds++; }

/* The firmware's key codes are the Mac's virtual key code times 2 plus 1 (the Plus keyboard's own form). ADB keys send the
 * virtual code itself, but for the four arrows, which have their own ADB codes. */
void     umac_kbd_event(uint8_t scancode, int down)
{
        uint8_t vk = scancode >> 1;
        static const uint8_t arrow[4] = { 0x3b, 0x3c, 0x3d, 0x3e };    /* left, right, down, up: virtual 0x7B..0x7E */
        pb100_key(vk >= 0x7b && vk <= 0x7e ? arrow[vk - 0x7b] : vk, down);
}

/* More instructions without moving the Mac's clock, for a host that is ahead of real time (as umac main.c) */
volatile uint32_t umac_extra_kcycles;
void     umac_run_extra(uint32_t cycles)
{
        if (pm.down || lid_frozen || setjmp(main_loop_jb))
                return;
        m68k_execute(cycles);
        umac_extra_kcycles += cycles >> 10;
}
