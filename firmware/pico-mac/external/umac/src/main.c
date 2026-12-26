/* umac
 *
 * Micro Mac 128K emulator
 *
 * Main file with:
 * - umac_ entry points,
 * - main loop,
 * - address decoding/memory map, dispatch to VIA/SCC/disc
 * - Keyboard/mouse event dispatch
 *
 * Copyright 2024 Matt Evans
 *
 * Small portions of m68k interrupt code, error handling taken from
 * Musashi, which is Copyright 1998-2002 Karl Stenerud.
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
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <setjmp.h>

#include "machw.h"
#include "m68k.h"
#include "via.h"
#include "scc.h"
#include "umac.h"
#include "rom.h"
#include "disc.h"

#ifdef PICO
#include "audio.h"
#include "pico.h"
#define FAST_FUNC(x)    __not_in_flash_func(x)
#else
#include "unix_audio.h"
#define FAST_FUNC(x)    x
#endif


#ifdef DEBUG
#define MDBG(...)       printf(__VA_ARGS__)
#else
#define MDBG(...)       do {} while(0)
#endif

#define MERR(...)       fprintf(stderr, __VA_ARGS__)

/* Data */
static unsigned int g_int_controller_pending = 0;      /* list of pending interrupts */
static unsigned int g_int_controller_highest_int = 0;  /* Highest pending interrupt */

uint8_t *_ram_base;
uint8_t *_rom_base;

int overlay = 1;
static uint64_t global_time_us = 0;
static int sim_done = 0;
static jmp_buf main_loop_jb;
volatile uint32_t debug_guest_pc;
volatile uint32_t debug_guest_sr;
volatile uint32_t debug_guest_a7;

static int disassemble = 0;
static uint8_t sound_page2 = 0;
/* Start above mute so alert/beep testing works even when the guest image
 * doesn't expose a convenient sound control UI.
 */
static uint8_t sound_volume = 7;
static uint8_t sound_enabled = 0;
static const int guest_tm_debug = 0;
static const int guest_runtime_diag = 0;
static unsigned int guest_sound_watch_writes_remaining = 0;
static unsigned int guest_sound_watch_sequence = 0;
static int guest_sound_watch_armed = 0;
static uint32_t guest_trap_patch_pc;
static uint16_t guest_trap_patch_opcode;
int guest_trap_patch_active;            /* m68kconf.h: call the hook again to put the trap back */
volatile uint8_t umac_fb_dirty[128];

#if UMAC_FAST
struct umac_fast umac_fast;             /* machw.h: all 0 until umac_init() */

/* Call after the overlay or a trap patch changes. The last 3 bytes of RAM are left to the full decode so that a long
 * never runs off the end here. */
static void umac_fast_update(void)
{
        unsigned int ram = overlay ? 0 : (RAM_SIZE <= ROM_ADDR ? RAM_SIZE : ROM_ADDR) - 3;
        unsigned int scr = RAM_SIZE - (FB_BYTES + 0x380) - 4;          /* FB_MARK() starts here */

        umac_fast.rd = ram;
        umac_fast.wr = ram < scr ? ram : scr;
        umac_fast.op = guest_trap_patch_active ? 0 : ram;
        m68k_set_fast_limits(umac_fast.rd, umac_fast.wr, umac_fast.op);
}
#else
#define umac_fast_update()      do { } while (0)
#endif
int umac_speed_x16 = 8 * 16;            /* guest cycles per microsecond, times 16: 8 MHz is a Mac Plus */

#define GUEST_TRACE_DEPTH 32
static uint32_t guest_trace_pc[GUEST_TRACE_DEPTH];
static uint16_t guest_trace_opcode[GUEST_TRACE_DEPTH];
static unsigned int guest_trace_index = 0;

#define UMAC_EXECLOOP_QUANTUM           5000
/* 250us was chosen to give the lowest-possible VIA timer latency, but
 * it costs a lot of per-loop overhead (setjmp + via_tick + mouse_tick
 * + kbd_check_work on every pass) and on the RP2350B it drops the
 * effective CPU rate to ~60% of a real Mac Plus while the Sound
 * Driver T1 is running — enough to stretch a 3-second `_Delay` to
 * 5 seconds. 5000us matches the no-timer fast path and still leaves
 * a 5ms worst-case latency, well under a 60 Hz vsync period. */
#define UMAC_TIMER_EXECLOOP_QUANTUM      5000

static void    update_overlay_layout(void);

static int guest_start_alert_compat(uint16_t alert_id)
{
#ifdef PICO
        return audio_alert_start(alert_id) ? 1 : 0;
#else
        return unix_audio_alert_start(alert_id) ? 1 : 0;
#endif
}

static void guest_restore_trap_patch(void)
{
        if (!guest_trap_patch_active)
                return;
        if (IS_RAM(guest_trap_patch_pc))
                RAM_WR16(CLAMP_RAM_ADDR(guest_trap_patch_pc), guest_trap_patch_opcode);
        guest_trap_patch_active = 0;
        umac_fast_update();
}

#if ROM_ADDR != 0x400000
/* System 7's SysBeep ends in the ROM's own beep, for the Simple Beep and for any alert sound it cannot play. Under a Mac Plus
 * ROM (version $75) it calls that beep at the address it has in a real Plus:
 *      cmpi.w #$0075,(a0) / bne.s / movea.l #$004011DC,a0 ... jsr (a0)
 * With more than 4 MB the ROM is at ROM_ADDR and $4011DC is empty RAM: the Mac ran through 3.6 MB of zeros and stopped in
 * system error 10. tools/relocate_rom_refs.py cannot reach
 * this code on the disk, the resource it is in is stored compressed. So the address is put right in the Mac's own copy of the
 * code, found by its bytes, each time SysBeep is called and the copy is not right yet (once per Mac start). */
static uint32_t guest_beep_fix_at;      /* where the corrected address is, 0: not found yet */
volatile uint32_t guest_beep_fixes;     /* for the debugger */

static void guest_fix_beep_rom_address(void)
{
        static const uint8_t pat[] = { 0x0c, 0x50, 0x00, 0x75, 0x66, 0x08, 0x20, 0x7c, 0x00, 0x40, 0x11, 0xdc };
        const uint32_t want = ROM_ADDR + 0x11dc;
        const uint32_t end = (RAM_SIZE < 0x100000 ? RAM_SIZE : 0x100000) - sizeof(pat);   /* system heap: seen at 0x2f84e */
        const uint8_t *ram = _ram_base;

        if (guest_beep_fix_at && RAM_RD32(guest_beep_fix_at) == want)
                return;
        guest_beep_fix_at = 0;
        for (uint32_t a = 0x400; a <= end; a += 2) {
                if (ram[a] != pat[0] || ram[a + 1] != pat[1] || memcmp(ram + a, pat, sizeof(pat)))
                        continue;
                RAM_WR32(a + 8, want);
                if (!guest_beep_fix_at)
                        guest_beep_fix_at = a + 8;
                guest_beep_fixes++;
        }
}
#else
#define guest_fix_beep_rom_address()    do { } while (0)
#endif

static int guest_patch_current_trap_to_nop(uint32_t pc, uint16_t opcode)
{
        if (!IS_RAM(pc))
                return 0;

        guest_restore_trap_patch();
        RAM_WR16(CLAMP_RAM_ADDR(pc), 0x4e71u);
        guest_trap_patch_pc = pc;
        guest_trap_patch_opcode = opcode;
        guest_trap_patch_active = 1;
        umac_fast_update();
        return 1;
}

////////////////////////////////////////////////////////////////////////////////

static int      m68k_dump_regs(char *buf, int len)
{
        int r;
        int orig_len = len;
        for (int i = 0; i < 8; i++) {
                r = snprintf(buf, len, "D%d: %08x  ", i, m68k_get_reg(NULL, M68K_REG_D0 + i));
                buf += r;
                len -= r;
        }
        *buf++ = '\n';
        len--;
        for (int i = 0; i < 8; i++) {
                r = snprintf(buf, len, "A%d: %08x  ", i, m68k_get_reg(NULL, M68K_REG_A0 + i));
                buf += r;
                len -= r;
        }
        *buf++ = '\n';
        len--;
        r = snprintf(buf, len, "SR: %08x  SP: %08x USP: %08x ISP: %08x MSP: %08x\n",
                     m68k_get_reg(NULL, M68K_REG_SR),
                     m68k_get_reg(NULL, M68K_REG_SP),
                     m68k_get_reg(NULL, M68K_REG_USP),
                     m68k_get_reg(NULL, M68K_REG_ISP),
                     m68k_get_reg(NULL, M68K_REG_MSP));
        return orig_len - len;
}

static const char *guest_exception_name(unsigned int vector)
{
        switch (vector) {
        case 4:
                return "illegal";
        case 10:
                return "a-line";
        case 11:
                return "f-line";
        default:
                return "exception";
        }
}

static int guest_exception_is_expected(unsigned int vector,
                                       unsigned int pc,
                                       unsigned int opcode)
{
        return vector == 4 &&
               ADR24(pc) == ROM_ADDR + 0x594u &&
               (opcode & 0xffffu) == 0x4e7bu;
}

static int guest_peek_word(uint32_t address, uint16_t *value)
{
        if (IS_RAM(address)) {
                *value = RAM_RD16(CLAMP_RAM_ADDR(address));
                return 1;
        }
        if (IS_ROM(address)) {
                *value = ROM_RD16(address & (ROM_SIZE - 1));
                return 1;
        }
        return 0;
}

static int guest_peek_byte(uint32_t address, uint8_t *value)
{
        if (IS_RAM(address)) {
                *value = RAM_RD8(CLAMP_RAM_ADDR(address));
                return 1;
        }
        if (IS_ROM(address)) {
                *value = ROM_RD8(address & (ROM_SIZE - 1));
                return 1;
        }
        return 0;
}

static int guest_peek_long(uint32_t address, uint32_t *value)
{
        if (IS_RAM(address)) {
                *value = RAM_RD32(CLAMP_RAM_ADDR(address));
                return 1;
        }
        if (IS_ROM(address)) {
                *value = ROM_RD32(address & (ROM_SIZE - 1));
                return 1;
        }
        return 0;
}

static void guest_dump_stack(FILE *stream, uint32_t sp)
{
        fprintf(stream, "Stack:");
        for (int i = 0; i < 8; i++) {
                uint32_t addr = sp + (i * 2);
                uint16_t value;

                if (!guest_peek_word(addr, &value))
                        break;
                fprintf(stream, " [%08x]=%04x", addr, value);
        }
        fprintf(stream, "\n");
}

static void guest_dump_trace(FILE *stream)
{
        fprintf(stream, "Trace:");
        for (unsigned int i = 0; i < GUEST_TRACE_DEPTH; i++) {
                unsigned int idx = (guest_trace_index + i) % GUEST_TRACE_DEPTH;

                if (!guest_trace_pc[idx] && !guest_trace_opcode[idx])
                        continue;
                fprintf(stream, " [%08x]=%04x", guest_trace_pc[idx], guest_trace_opcode[idx]);
        }
        fprintf(stream, "\n");
}

static void guest_snapshot_fatal_exception(unsigned int vector,
                                           unsigned int pc,
                                           unsigned int opcode,
                                           uint32_t sr,
                                           uint32_t sp)
{
        extern volatile uint32_t guest_fatal_latched;
        extern volatile uint32_t guest_fatal_vector;
        extern volatile uint32_t guest_fatal_pc;
        extern volatile uint32_t guest_fatal_opcode;
        extern volatile uint32_t guest_fatal_sr;
        extern volatile uint32_t guest_fatal_sp;
        extern volatile uint32_t guest_fatal_trace_index;
        extern volatile uint32_t guest_fatal_dar[16];
        extern volatile uint32_t guest_fatal_trace_pc[32];
        extern volatile uint16_t guest_fatal_trace_opcode[32];

        if (guest_fatal_latched)
                return;

        guest_fatal_vector = vector;
        guest_fatal_pc = pc;
        guest_fatal_opcode = opcode;
        guest_fatal_sr = sr;
        guest_fatal_sp = sp;
        guest_fatal_trace_index = guest_trace_index;

        for (unsigned int i = 0; i < 8; i++)
                guest_fatal_dar[i] = m68k_get_reg(NULL, M68K_REG_D0 + i);
        for (unsigned int i = 0; i < 8; i++)
                guest_fatal_dar[8 + i] = m68k_get_reg(NULL, M68K_REG_A0 + i);
        for (unsigned int i = 0; i < GUEST_TRACE_DEPTH; i++) {
                guest_fatal_trace_pc[i] = guest_trace_pc[i];
                guest_fatal_trace_opcode[i] = guest_trace_opcode[i];
        }

        guest_fatal_latched = 1;
}

static void guest_log_sound_lowmem_snapshot(const char *tag, uint32_t pc)
{
        uint8_t sound_vars0 = 0;
        uint8_t sound_vars1 = 0;
        uint32_t sound_base = 0;
        uint32_t sound_vbl = 0;
        uint32_t sound_dce = 0;
        uint8_t sound_active = 0;
        uint8_t sound_level = 0;
        uint16_t cur_pitch = 0;
        uint16_t sound_last = 0;
        uint8_t sysparam[0x14] = {0};

        guest_peek_byte(0x0262u, &sound_vars0);
        guest_peek_byte(0x0263u, &sound_vars1);
        guest_peek_long(0x0266u, &sound_base);
        guest_peek_long(0x026au, &sound_vbl);
        guest_peek_long(0x027au, &sound_dce);
        guest_peek_byte(0x027eu, &sound_active);
        guest_peek_byte(0x027fu, &sound_level);
        guest_peek_word(0x0280u, &cur_pitch);
        guest_peek_word(0x0282u, &sound_last);
        for (unsigned int i = 0; i < sizeof(sysparam); i++)
                guest_peek_byte(0x01f8u + i, &sysparam[i]);

        fprintf(stderr,
                "SOUND LM %s seq=%u pc=%08x vars=%02x%02x base=%08x vbl=%08x dce=%08x active=%02x level=%02x pitch=%04x last=%04x sysparam=",
                tag,
                guest_sound_watch_sequence,
                pc,
                sound_vars0,
                sound_vars1,
                sound_base,
                sound_vbl,
                sound_dce,
                sound_active,
                sound_level,
                cur_pitch,
                sound_last);
        for (unsigned int i = 0; i < sizeof(sysparam); i++)
                fprintf(stderr, "%02x", sysparam[i]);
        fprintf(stderr, "\n");
        fflush(stderr);
}

static void guest_log_bad_write(const char *kind, unsigned int address, unsigned int value)
{
        static unsigned int last_address;
        static unsigned int last_value;
        static uint32_t last_pc;
        static const char *last_kind;
        static unsigned int repeat_count;
        uint32_t pc = m68k_get_reg(NULL, M68K_REG_PPC);

        if (!guest_tm_debug)
                return;

        if (last_address == address && last_value == value && last_pc == pc && last_kind == kind) {
                repeat_count++;
                if ((repeat_count & 0x3f) == 0) {
                        fprintf(stderr,
                                "GUEST BAD WRITE repeat kind=%s pc=%08x addr=%08x value=%08x count=%u\n",
                                kind, pc, address, value, repeat_count + 1);
                }
                return;
        }

        last_address = address;
        last_value = value;
        last_pc = pc;
        last_kind = kind;
        repeat_count = 0;

        fprintf(stderr, "GUEST BAD WRITE kind=%s pc=%08x addr=%08x value=%08x\n",
                kind, pc, address, value);
        guest_dump_trace(stderr);
        fflush(stderr);
}

static void FAST_FUNC(guest_trace_watch_write)(const char *kind, unsigned int address, unsigned int value)
{
        uint32_t addr24 = ADR24(address);
        uint32_t pc;
        uint32_t sound_lowmem_start = 0x0260u;
        uint32_t sound_lowmem_end = 0x0284u;
        uint32_t sound_buf0_start = RAM_SIZE - 0x300u;
        uint32_t sound_buf1_start = RAM_SIZE - 0x5f00u;
        uint32_t sound_buf0_end = sound_buf0_start + 740u;
        uint32_t sound_buf1_end = sound_buf1_start + 740u;

        if (!guest_sound_watch_writes_remaining && !guest_tm_debug)
                return;
        if (!((addr24 >= sound_lowmem_start && addr24 < sound_lowmem_end) ||
              (addr24 >= sound_buf0_start && addr24 < sound_buf0_end) ||
              (addr24 >= sound_buf1_start && addr24 < sound_buf1_end))) {
                if (!guest_tm_debug)
                        return;
                if (addr24 < 0x280040u || addr24 > 0x280060u)
                        return;
        }
        if (guest_sound_watch_writes_remaining == 0 && !guest_tm_debug)
                return;

        pc = m68k_get_reg(NULL, M68K_REG_PPC);
        fprintf(stderr,
                "SOUND WRITE seq=%u rem=%u kind=%s pc=%08x addr=%08x adr24=%06x value=%08x\n",
                guest_sound_watch_sequence,
                guest_sound_watch_writes_remaining,
                kind,
                pc,
                address,
                addr24,
                value);
        guest_dump_trace(stderr);
        fflush(stderr);
        if (guest_sound_watch_writes_remaining)
                guest_sound_watch_writes_remaining--;
}

void cpu_guest_exception_notify(unsigned int vector, unsigned int pc, unsigned int opcode)
{
        static unsigned int last_vector;
        static unsigned int last_pc;
        static unsigned int last_opcode;
        static unsigned int repeat_count;
        static int expected_probe_noted;
        char buff[500];
        char dasm[100];
        uint32_t sr = m68k_get_reg(NULL, M68K_REG_SR);
        uint32_t sp = m68k_get_reg(NULL, M68K_REG_SP);
        int expected = guest_exception_is_expected(vector, pc, opcode);

        if (!expected) {
                extern volatile uint32_t guest_last_exception_vector;
                extern volatile uint32_t guest_last_exception_pc;
                extern volatile uint32_t guest_last_exception_opcode;
                extern volatile uint32_t guest_last_exception_sr;
                extern volatile uint32_t guest_last_exception_sp;
                extern volatile uint32_t guest_exception_count;

                guest_last_exception_vector = vector;
                guest_last_exception_pc = pc;
                guest_last_exception_opcode = opcode;
                guest_last_exception_sr = sr;
                guest_last_exception_sp = sp;
                guest_exception_count++;
        }

        if (vector == 10)
                return;

        if (expected) {
                if (!expected_probe_noted) {
                        fprintf(stderr,
                                "GUEST NOTE expected ROM CPU probe illegal pc=%08x opcode=%04x\n",
                                pc, opcode & 0xffffu);
                        fflush(stderr);
                        expected_probe_noted = 1;
                }
                return;
        }

        guest_snapshot_fatal_exception(vector, pc, opcode, sr, sp);

        if (last_vector == vector && last_pc == pc && last_opcode == opcode) {
                repeat_count++;
                if ((repeat_count & 0x3f) == 0) {
                        fprintf(stderr,
                                "GUEST EXC repeat vector=%u (%s) pc=%08x opcode=%04x count=%u\n",
                                vector, guest_exception_name(vector), pc, opcode & 0xffff, repeat_count + 1);
                }
                return;
        }

        last_vector = vector;
        last_pc = pc;
        last_opcode = opcode;
        repeat_count = 0;

        m68k_disassemble(dasm, pc, M68K_CPU_TYPE_68000);
        fprintf(stderr,
                "GUEST FATAL latch vector=%u (%s) pc=%08x opcode=%04x sr=%04x sp=%08x\n",
                vector, guest_exception_name(vector), pc, opcode & 0xffffu,
                sr & 0xffffu, sp);
        fprintf(stderr,
                "GUEST EXC vector=%u (%s) pc=%08x opcode=%04x sr=%04x sp=%08x instr=%s\n",
                vector, guest_exception_name(vector), pc, opcode & 0xffff, sr & 0xffff, sp, dasm);
        m68k_dump_regs(buff, sizeof(buff));
        fprintf(stderr, "%s", buff);
        guest_dump_stack(stderr, sp);
        guest_dump_trace(stderr);
        fflush(stderr);
}

/* Exit with an error message.  Use printf syntax. */
void exit_error(char* fmt, ...)
{
	static int guard_val = 0;
	char buff[500];
	unsigned int pc;
	va_list args;

	if(guard_val)
		return;
	else
		guard_val = 1;

	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
	fprintf(stderr, "\n");
	pc = m68k_get_reg(NULL, M68K_REG_PPC);
	m68k_disassemble(buff, pc, M68K_CPU_TYPE_68000);
	fprintf(stderr, "At %04x: %s\n", pc, buff);

        m68k_dump_regs(buff, 500);
        fprintf(stderr, "%s", buff);
        sim_done = 1;
        longjmp(main_loop_jb, 1);
}


////////////////////////////////////////////////////////////////////////////////
// VIA-related controls
static void     via_ra_changed(uint8_t val)
{
        static uint8_t oldval = 0x10;
        // 7 = scc w/req,a,b (in, indicates RX pending, w/o IRQ)
        // 6 = vid.pg2 (screen buffer select)
        // 5 = hd.sel (SEL line, select head)
        // 4 = overlay
        // 3 = snd.pg2 (sound buffer select)
        // [2:0] = sound volume
        overlay = !!(val & 0x10);
        umac_fast_update();
        if ((oldval ^ val) & 0x10) {
                MDBG("OVERLAY CHANGING\n");
                update_overlay_layout();
        }

        sound_page2 = !!(val & 0x08);
        sound_volume = val & 0x07;
        oldval = val;
}

/* Mac Plus RTC/PRAM emulation.
 *
 * The RTC chip communicates via a serial protocol over VIA Port B:
 *   Bit 0: rtcData  (bidirectional serial data)
 *   Bit 1: rtcClk   (serial clock, CPU drives, data sampled on rising edge)
 *   Bit 2: rtcEnb   (chip enable, active LOW)
 *
 * Command byte (shifted in MSB first, 8 bits):
 *   Bit 7:   0 = normal, 1 = extended/write-protect
 *   Bit 6:   0 = seconds register, 1 = PRAM
 *   Bits 5-2: register address
 *   Bit 1:   0
 *   Bit 0:   1 = read, 0 = write
 *
 * For xPRAM (extended 256-byte PRAM, Mac Plus and later):
 *   First byte:  0b00111saa  where s=1, aa = addr[7:6]
 *   Second byte: 0baaaaaa00  where aaaaaa = addr[5:0]
 *   Then 8-bit read or write
 */
#define RTC_PRAM_SIZE   256
#define RTC_DATA_BIT    0x01
#define RTC_CLK_BIT     0x02
#define RTC_ENB_BIT     0x04

static uint8_t  rtc_pram[RTC_PRAM_SIZE];
static uint32_t rtc_seconds = 0xB4A5C000u; /* ~2000-01-15 in Mac epoch: what the Mac shows with no host clock */

/* The host's real clock. Set before the Mac starts; tick once a second; umac_rtc_guest_writes goes up
 * each time the Mac writes a byte of the seconds register (somebody set the clock), so the host can store it. */
volatile uint32_t umac_rtc_guest_writes;
void     umac_rtc_set_seconds(uint32_t mac_seconds) { rtc_seconds = mac_seconds; }
uint32_t umac_rtc_get_seconds(void) { return rtc_seconds; }
void     umac_rtc_tick(void) { rtc_seconds++; }
static uint8_t  rtc_write_protect = 0;

static int      rtc_state = 0;     /* 0=idle, 1=receiving cmd, 2=receiving data, 3=sending data */
static uint8_t  rtc_shift_reg = 0;
static int      rtc_bit_count = 0;
static uint8_t  rtc_command = 0;
static uint8_t  rtc_out_byte = 0;  /* byte being shifted out for reads */
static int      rtc_xpram_mode = 0;
static int      rtc_xpram_is_read = 0;
static uint16_t rtc_xpram_addr = 0;
static uint8_t  rtc_last_rb = 0x04; /* rtcEnb deasserted (high) at startup */
static uint8_t  rtc_data_out = 0;   /* current value driven on rtcData for reads */
static uint8_t  rtc_xpram_cmd1 = 0;
static unsigned int rtc_xpram_trace_count = 0;

static uint16_t guest_current_alert_id(void)
{
        return ((uint16_t)rtc_pram[0x7cu] << 8) | rtc_pram[0x7du];
}

static void rtc_init(void)
{
        memset(rtc_pram, 0, sizeof(rtc_pram));
        /* Sensible defaults: volume=5 (PRAM byte 0x08 bits 2:0),
         * alert sound = 2 (varies by OS version). Most PRAM bytes
         * can be left at 0; the OS will write its own values. */
        rtc_pram[0x08] = 0x05; /* speaker volume 5 */
}

static uint8_t rtc_read_register(uint8_t cmd)
{
        int is_pram = (cmd >> 6) & 1;
        int addr = (cmd >> 2) & 0x0F;

        if (is_pram) {
                return rtc_pram[addr];
        } else {
                /* Seconds register: byte 0 is the lowest (Inside Macintosh III-39) */
                return (uint8_t)(rtc_seconds >> (8 * (addr & 3)));
        }
}

static void rtc_write_register(uint8_t cmd, uint8_t data)
{
        int is_pram = (cmd >> 6) & 1;
        int addr = (cmd >> 2) & 0x0F;

        if (rtc_write_protect)
                return;

        if (is_pram) {
                rtc_pram[addr] = data;
        } else {
                /* Seconds register: byte 0 is the lowest */
                int shift = 8 * (addr & 3);
                rtc_seconds = (rtc_seconds & ~((uint32_t)0xFF << shift)) |
                              ((uint32_t)data << shift);
                umac_rtc_guest_writes++;
        }
}

static void rtc_process_rb(uint8_t val)
{
        uint8_t enb = val & RTC_ENB_BIT;
        uint8_t clk = val & RTC_CLK_BIT;
        uint8_t data = val & RTC_DATA_BIT;
        uint8_t old_enb = rtc_last_rb & RTC_ENB_BIT;
        uint8_t old_clk = rtc_last_rb & RTC_CLK_BIT;
        rtc_last_rb = val;

        /* CE deasserted (high) → reset state machine */
        if (enb) {
                rtc_state = 0;
                rtc_bit_count = 0;
                rtc_xpram_mode = 0;
                rtc_xpram_is_read = 0;
                rtc_data_out = 0;
                return;
        }

        /* CE just asserted (went low) → start receiving command */
        if (!enb && old_enb) {
                rtc_state = 1; /* receiving command */
                rtc_bit_count = 0;
                rtc_shift_reg = 0;
                rtc_xpram_mode = 0;
                rtc_xpram_is_read = 0;
                return;
        }

        /* Rising clock edge → shift in a bit (for command/write phases) */
        if (clk && !old_clk) {
                if (rtc_state == 1) {
                        /* Receiving command byte */
                        rtc_shift_reg = (rtc_shift_reg << 1) | (data ? 1 : 0);
                        rtc_bit_count++;
                        if (rtc_bit_count == 8) {
                                rtc_command = rtc_shift_reg;
                                int is_read = rtc_command & 0x01;

                                /* Check for extended PRAM command. xPRAM uses a
                                 * two-byte RTC opcode: 0x38..0x3f for writes or
                                 * 0xb8..0xbf for reads, with addr[7:5] in bits
                                 * [2:0] of the first byte and addr[4:0] in bits
                                 * [6:2] of the second byte.
                                 */
                                if ((rtc_command & 0x78) == 0x38) {
                                        rtc_xpram_cmd1 = rtc_command;
                                        if (rtc_xpram_trace_count < 16) {
                                                fprintf(stderr,
                                                        "RTC XPRAM CMD1=%02x\n",
                                                        rtc_command);
                                                fflush(stderr);
                                        }
                                        rtc_xpram_mode = 1;
                                        rtc_xpram_is_read = (rtc_command & 0x80u) ? 1 : 0;
                                        rtc_xpram_addr = ((uint16_t)(rtc_command & 0x07)) << 5;
                                        rtc_state = 4; /* receive second address byte */
                                        rtc_bit_count = 0;
                                        rtc_shift_reg = 0;
                                        return;
                                }

                                /* The clock itself, z00xaa01: z = 1 reads, z = 0 writes byte aa of the seconds
                                 * count (Inside Macintosh III-39); x is not decoded, and the Plus ROM reads the
                                 * count once as 0x9D..0x91 and once as 0x8D..0x81 and wants both the same (traced
                                 * 2026-12-21). Until then the reads were taken for the write-protect command below
                                 * and answered nothing, and the writes (0x01 ..) were taken for reads because bit 0,
                                 * always set, was read as the direction: the Mac started every time at 1 January 1904
                                 * and could not set its clock. */
                                if ((rtc_command & 0x63) == 0x01) {
                                        if (rtc_command & 0x80) {
                                                rtc_out_byte = rtc_read_register(rtc_command & 0x0c);
                                                rtc_state = 3;
                                                rtc_bit_count = 0;
                                                rtc_data_out = (rtc_out_byte >> 7) & 1;
                                        } else {
                                                rtc_command &= 0x0c;    /* seconds byte aa, for rtc_write_register() */
                                                rtc_state = 2;
                                                rtc_bit_count = 0;
                                                rtc_shift_reg = 0;
                                        }
                                        return;
                                }

                                /* Check for write-protect command */
                                if ((rtc_command & 0xC1) == 0x81) {
                                        /* 1x...x01 = write-protect set/clear */
                                        rtc_state = 0;
                                        return;
                                }

                                if (is_read) {
                                        /* Read: prepare output byte */
                                        rtc_out_byte = rtc_read_register(rtc_command);
                                        rtc_state = 3; /* sending data */
                                        rtc_bit_count = 0;
                                        rtc_data_out = (rtc_out_byte >> 7) & 1;
                                } else {
                                        rtc_state = 2; /* receiving write data */
                                        rtc_bit_count = 0;
                                        rtc_shift_reg = 0;
                                }
                        }
                } else if (rtc_state == 4) {
                        rtc_shift_reg = (rtc_shift_reg << 1) | (data ? 1 : 0);
                        rtc_bit_count++;
                        if (rtc_bit_count == 8) {
                                if (rtc_xpram_trace_count < 16) {
                                        fprintf(stderr,
                                                "RTC XPRAM CMD2=%02x addr=%02x read=%d\n",
                                                rtc_shift_reg,
                                                (unsigned int)(rtc_xpram_addr |
                                                               ((rtc_shift_reg >> 2) & 0x1F)),
                                                rtc_xpram_is_read);
                                        fflush(stderr);
                                        rtc_xpram_trace_count++;
                                }
                                rtc_xpram_addr |= (rtc_shift_reg >> 2) & 0x1F;
                                if (rtc_xpram_is_read) {
                                        rtc_out_byte = rtc_pram[rtc_xpram_addr];
                                        rtc_state = 3;
                                        rtc_bit_count = 0;
                                        rtc_data_out = (rtc_out_byte >> 7) & 1;
                                } else {
                                        rtc_state = 2;
                                        rtc_bit_count = 0;
                                        rtc_shift_reg = 0;
                                }
                        }
                } else if (rtc_state == 2) {
                        /* Receiving write data byte */
                        rtc_shift_reg = (rtc_shift_reg << 1) | (data ? 1 : 0);
                        rtc_bit_count++;
                        if (rtc_bit_count == 8) {
                                if (rtc_xpram_mode) {
                                        rtc_pram[rtc_xpram_addr] = rtc_shift_reg;
                                        rtc_state = 0;
                                } else {
                                        rtc_write_register(rtc_command, rtc_shift_reg);
                                        rtc_state = 0;
                                }
                        }
                }
        }

        /* Falling clock edge → shift out a bit (for read phase) */
        if (!clk && old_clk) {
                if (rtc_state == 3) {
                        /* Each falling edge puts the next bit out, the first one included: the ROM's read loop
                         * is clock low, clock high, read. Until 2026-12-21 the first bit was already out when the
                         * command ended and the first falling edge moved on to the second, so the Mac read every
                         * byte one bit to the left (seen once the clock was readable: B4 A5 C0 came back 68 4B 80). */
                        if (rtc_bit_count < 8)
                                rtc_data_out = (rtc_out_byte >> (7 - rtc_bit_count)) & 1;
                        else
                                rtc_state = 0;
                        rtc_bit_count++;
                }
        }
}

static void     via_rb_changed(uint8_t val)
{
        // 7 = sound enable (compact Mac VIA PB7, active low)
        // 6 = hblank
        // 5 = mouse8 (in, mouse Y2)
        // 4 = mouse4 (in, mouse X2)
        // 3 = mouse7 (in, 0 = button pressed)
        // [2:0] = RTC controls
        sound_enabled = !(val & 0x80);
        rtc_process_rb(val);
}

static uint8_t  via_ra_in(void)
{
        return 0;
}

// Quadrature bits read from B[5:4] (Y=5, X=4)
static uint8_t via_quadbits = 0;
static uint8_t via_mouse_pressed = 0;

static uint8_t  via_rb_in(void)
{
        uint8_t v = via_quadbits;
        // Mouse not pressed!
        if (!via_mouse_pressed)
                v |= (1 << 3);
        /* RTC data output: bit 0 carries the current read-back bit
         * from the RTC chip during a read transaction. */
        if (rtc_data_out)
                v |= RTC_DATA_BIT;
        return v;
}

/* Keyboard interface:
 *
 * Very roughly, it uses CB2 as bidirectional data and CB1 as clock
 * always from keyboard.  There's a handshake with the mac driving
 * data low as a "request to start clocking", with the kbd receiving a
 * byte (clocking out from SR) after that.  The mac does this by
 * "transmitting a byte" of all zeroes, which looks like pulling data
 * low.
 *
 * The VIA SR has a sequence of interrupts as follows:
 * - Mac pulls data low (transmits zero) then immediately loads SR
 *   with the data to TX (a command such as Inquiry)
 * - The VIA asserts SR IRQ when the command's transmitted (the kbd
 *   has woken and clocked it out).
 * - The keyboard -- some time later, importantly -- responds with
 *   a byte in SR, and VIA asserts SR IRQ again.
 *
 * The keyboard does nothing except for respond to commands from the
 * host (i.e. there's nothing proactively transmitted).
 */
#define KBD_CMD_GET_MODEL       0x16
#define KBD_CMD_INQUIRY         0x10
#define KBD_CMD_INSTANT         0x14    /* the second byte of a key with the 0x79 prefix */
#define KBD_PREFIX              0x79
#define KBD_MODEL               5
#define KBD_RSP_NULL            0x7b

static int kbd_last_cmd = 0;
static uint64_t kbd_last_cmd_time = 0;

static void     via_sr_tx(uint8_t data)
{
        if (kbd_last_cmd) {
                MDBG("KBD: Oops, transmitting %02x whilst cmd %02x pending!\n",
                     data, kbd_last_cmd);
        }
        kbd_last_cmd = data;
        kbd_last_cmd_time = global_time_us;
}

static uint8_t kbd_evt[64];             /* bytes waiting for the Mac to ask */
static unsigned int kbd_evt_in, kbd_evt_out;
/* Emulate the keyboard: receive commands (such as an inquiry, polling
 * for keypresses) and respond using via_sr_rx().
 */
static void     kbd_rx(uint8_t data)
{
        /* Respond to requests with potted keyboard banter */
        switch (data) {
        case KBD_CMD_GET_MODEL:
                via_sr_rx(0x01 | (KBD_MODEL << 1));
                break;
        case KBD_CMD_INQUIRY:
        case KBD_CMD_INSTANT:
                if (kbd_evt_in == kbd_evt_out) {
                        via_sr_rx(KBD_RSP_NULL);
                } else {
                        via_sr_rx(kbd_evt[kbd_evt_out++ % sizeof(kbd_evt)]);
                }
        break;

        default:
                MERR("KBD: Unhandled TX %02x\n", data);
        }
}

static void     kbd_check_work(void)
{
        /* Process a keyboard command a little later than the transmit
         * time (i.e. not immediately, which makes the mac feel rushed
         * and causes it to ignore the response to punish our
         * hastiness).
         */
        if (kbd_last_cmd &&
            ((global_time_us - kbd_last_cmd_time) > UMAC_EXECLOOP_QUANTUM)) {
                MDBG("KBD: got cmd 0x%x\n", kbd_last_cmd);
                kbd_rx(kbd_last_cmd);
                kbd_last_cmd = 0;
        }
}

void    umac_kbd_event(uint8_t scancode, int down)
{
        /* scancode is the Mac's virtual key code times 2 plus 1. Codes from 0x40 (arrows, Page keys, number pad) do not fit in a
         * keyboard byte, where bit 7 means released: the Mac Plus keyboard sends them with 0x79 in front, less 0x40. */
        unsigned int vk = scancode >> 1, room = sizeof(kbd_evt) - (kbd_evt_in - kbd_evt_out);

        if (room < 2)
                return;
        if (vk >= 0x40)
                kbd_evt[kbd_evt_in++ % sizeof(kbd_evt)] = KBD_PREFIX;
        kbd_evt[kbd_evt_in++ % sizeof(kbd_evt)] = ((vk & 0x3f) << 1) | 1 | (down ? 0 : 0x80);
}

// VIA IRQ output hook:
static void     via_irq_set(int status)
{
        MDBG("[IRQ: VIA IRQ %d]\n", status);
        if (status) {
                // IRQ is asserted
                m68k_set_virq(1, 1);
        } else {
                // IRQ de-asserted
                m68k_set_virq(1, 0);
        }
}

// Ditto, for SCC
static struct umac_serial serial_cb;
void    umac_set_serial(const struct umac_serial *s)
{
        serial_cb = *s;
}

static int scc_irq_state = 0;
static void     scc_irq_set(int status)
{
        MDBG("[IRQ: SCC IRQ %d]\n", status);
        if (status) {
                m68k_set_virq(2, 1);
        } else {
                m68k_set_virq(2, 0);
        }
        scc_irq_state = status;
}

////////////////////////////////////////////////////////////////////////////////
// IWM

static uint8_t iwm_regs[16];

void    iwm_write(unsigned int address, uint8_t data)
{
        unsigned int r = (address >> 9) & 0xf;
        MDBG("[IWM: WR %02x -> %d]\n", data, r);
        switch (r) {
        default:
                MDBG("[IWM: unhandled WR %02x to reg %d]\n", data, r);
        }
        iwm_regs[r] = data;
}

uint8_t iwm_read(unsigned int address)
{
        unsigned int r = (address >> 9) & 0xf;
        uint8_t data = iwm_regs[r];
        switch (r) {
        case 8:
                data = 0xff;
                break;
        case 14:
                data = 0x1f;
                break;
        default:
                MDBG("[IWM: unhandled RD of reg %d]\n", r);
        }
        MDBG("[IWM: RD %d <- %02x]\n", r, data);
        return data;
}

////////////////////////////////////////////////////////////////////////////////

static unsigned int  FAST_FUNC(cpu_read_instr_normal)(unsigned int address)
{
        /* Can check for 0x400000 (ROM) and otherwise RAM */
        if ((address & 0xf00000) != ROM_ADDR)
                return RAM_RD_ALIGNED_BE16(CLAMP_RAM_ADDR(address));
        else
                return ROM_RD_ALIGNED_BE16(address & (ROM_SIZE - 1));
}

static unsigned int  FAST_FUNC(cpu_read_instr_overlay)(unsigned int address)
{
        /* Need to check for both 0=ROM, 0x400000=ROM, and RAM at 0x600000...
         */
        if (IS_ROM(address))
                return ROM_RD_ALIGNED_BE16(address & (ROM_SIZE - 1));
        else /* RAM */
                return RAM_RD_ALIGNED_BE16(CLAMP_RAM_ADDR(address));
}

unsigned int (*cpu_read_instr)(unsigned int address) = cpu_read_instr_overlay;

/* Read data from RAM, ROM, or a device */
#if UMAC_FAST
static unsigned int cpu_read_byte_far(unsigned int address);
unsigned int    FAST_FUNC(cpu_read_byte)(unsigned int address)
{
        if (__builtin_expect(address < umac_fast.rd, 1))
                return UMAC_RAM[address];
        return cpu_read_byte_far(address);
}
static __attribute__((noinline)) unsigned int    FAST_FUNC(cpu_read_byte_far)(unsigned int address)
#else
unsigned int    FAST_FUNC(cpu_read_byte)(unsigned int address)
#endif
{
        uint32_t pseudo_value;
        /* Most likely a RAM access, followed by a ROM access, then I/O */
        if (IS_RAM(address))
                return RAM_RD8(CLAMP_RAM_ADDR(address));
        if (IS_ROM(address))
                return ROM_RD8(address & (ROM_SIZE - 1));
        if (disc_pseudo_addr_read(address, 1, &pseudo_value))
                return pseudo_value;

        // decode IO etc
        if (IS_VIA(address))
                return via_read(address);
        if (IS_IWM(address))
                return iwm_read(address);
        if (IS_SCC_RD(address))
                return scc_read(address);
        if (IS_DUMMY(address))
                return 0;

        printf("Attempted to read byte from address %08x\n", address);
        return 0;
}

#if UMAC_FAST
static unsigned int cpu_read_word_far(unsigned int address);
unsigned int    FAST_FUNC(cpu_read_word)(unsigned int address)
{
        if (__builtin_expect(address < umac_fast.rd, 1))
                return mem_rd16(UMAC_RAM + address);
        return cpu_read_word_far(address);
}
static __attribute__((noinline)) unsigned int    FAST_FUNC(cpu_read_word_far)(unsigned int address)
#else
unsigned int    FAST_FUNC(cpu_read_word)(unsigned int address)
#endif
{
        uint32_t pseudo_value;
        if (IS_RAM(address))
                return RAM_RD16(CLAMP_RAM_ADDR(address));
        if (IS_ROM(address))
                return ROM_RD16(address & (ROM_SIZE - 1));
        if (disc_pseudo_addr_read(address, 2, &pseudo_value))
                return pseudo_value;

        if (IS_TESTSW(address))
                return 0;

        exit_error("Attempted to read word from address %08x", address);
        return 0;
}

#if UMAC_FAST
static unsigned int cpu_read_long_far(unsigned int address);
unsigned int    FAST_FUNC(cpu_read_long)(unsigned int address)
{
        if (__builtin_expect(address < umac_fast.rd, 1))
                return mem_rd32(UMAC_RAM + address);
        return cpu_read_long_far(address);
}
static __attribute__((noinline)) unsigned int    FAST_FUNC(cpu_read_long_far)(unsigned int address)
#else
unsigned int    FAST_FUNC(cpu_read_long)(unsigned int address)
#endif
{
        uint32_t pseudo_value;
        if (IS_RAM(address))
                return RAM_RD32(CLAMP_RAM_ADDR(address));
        if (IS_ROM(address))
                return ROM_RD32(address & (ROM_SIZE - 1));
        if (disc_pseudo_addr_read(address, 4, &pseudo_value))
                return pseudo_value;

        if (IS_TESTSW(address))
                return 0;

        exit_error("Attempted to read long from address %08x", address);
        return 0;
}


unsigned int    cpu_read_word_dasm(unsigned int address)
{
        if (IS_RAM(address))
                return RAM_RD16(CLAMP_RAM_ADDR(address));
        if (IS_ROM(address))
                return ROM_RD16(address & (ROM_SIZE - 1));

        exit_error("Disassembler attempted to read word from address %08x", address);
        return 0;
}

unsigned int    cpu_read_long_dasm(unsigned int address)
{
        if (IS_RAM(address))
                return RAM_RD32(CLAMP_RAM_ADDR(address));
        if (IS_ROM(address))
                return ROM_RD32(address & (ROM_SIZE - 1));

        exit_error("Dasm attempted to read long from address %08x", address);
        return 0;
}


/* Write data to RAM or a device */
#if UMAC_FAST
static void cpu_write_byte_far(unsigned int address, unsigned int value);
void    FAST_FUNC(cpu_write_byte)(unsigned int address, unsigned int value)
{
        if (__builtin_expect(address < umac_fast.wr, 1)) {
                UMAC_RAM[address] = (uint8_t)value;
                return;
        }
        cpu_write_byte_far(address, value);
}
static __attribute__((noinline)) void    FAST_FUNC(cpu_write_byte_far)(unsigned int address, unsigned int value)
#else
void    FAST_FUNC(cpu_write_byte)(unsigned int address, unsigned int value)
#endif
{
        if (IS_RAM(address)) {
                uint32_t a = CLAMP_RAM_ADDR(address);
                if (guest_runtime_diag || guest_tm_debug)
                        guest_trace_watch_write("byte", address, value & 0xff);
                RAM_WR8(a, value);
                FB_MARK(a);
                return;
        }
        if (disc_pseudo_addr_write(address, 1, value))
                return;

        // decode IO
        if (IS_VIA(address)) {
                via_write(address, value);
                return;
        }
        if (IS_IWM(address)) {
                iwm_write(address, value);
                return;
        }
        if (IS_SCC_WR(address)) {
                scc_write(address, value);
                return;
        }
        if (IS_DUMMY(address))
                return;
        if (address == PV_SONY_ADDR) {
                int r = disc_pv_hook(value);
                if (r)
                        exit_error("Disc PV hook failed (%02x)", value);
                return;
        }
        guest_log_bad_write("byte", address, value & 0xff);
        { static uint32_t bad_w8_count; if (++bad_w8_count <= 20) printf("Ignoring write %02x to address %08x\n", value&0xff, address); }
}

#if UMAC_FAST
static void cpu_write_word_far(unsigned int address, unsigned int value);
void    FAST_FUNC(cpu_write_word)(unsigned int address, unsigned int value)
{
        if (__builtin_expect(address < umac_fast.wr, 1)) {
                mem_wr16(UMAC_RAM + address, value);
                return;
        }
        cpu_write_word_far(address, value);
}
static __attribute__((noinline)) void    FAST_FUNC(cpu_write_word_far)(unsigned int address, unsigned int value)
#else
void    FAST_FUNC(cpu_write_word)(unsigned int address, unsigned int value)
#endif
{
        if (IS_RAM(address)) {
                uint32_t a = CLAMP_RAM_ADDR(address);
                if (guest_runtime_diag || guest_tm_debug)
                        guest_trace_watch_write("word", address, value & 0xffff);
                RAM_WR16(a, value);
                FB_MARK(a);
                return;
        }
        if (disc_pseudo_addr_write(address, 2, value))
                return;
        guest_log_bad_write("word", address, value & 0xffff);
        { static uint32_t bad_w16_count; if (++bad_w16_count <= 20) printf("Ignoring write %04x to address %08x\n", value&0xffff, address); }
}

#if UMAC_FAST
static void cpu_write_long_far(unsigned int address, unsigned int value);
void    FAST_FUNC(cpu_write_long)(unsigned int address, unsigned int value)
{
        if (__builtin_expect(address < umac_fast.wr, 1)) {
                mem_wr32(UMAC_RAM + address, value);
                return;
        }
        cpu_write_long_far(address, value);
}
static __attribute__((noinline)) void    FAST_FUNC(cpu_write_long_far)(unsigned int address, unsigned int value)
#else
void    FAST_FUNC(cpu_write_long)(unsigned int address, unsigned int value)
#endif
{
        if (IS_RAM(address)) {
                uint32_t a = CLAMP_RAM_ADDR(address);
                if (guest_runtime_diag || guest_tm_debug)
                        guest_trace_watch_write("long", address, value);
                RAM_WR32(a, value);
                FB_MARK(a);
                return;
        }
        if (disc_pseudo_addr_write(address, 4, value))
                return;
        guest_log_bad_write("long", address, value);
        { static uint32_t bad_w32_count; if (++bad_w32_count <= 20) printf("Ignoring write %08x to address %08x\n", value, address); }
}

/* Update function pointers for memory accessors based on overlay state/memory map layout */
static void     update_overlay_layout(void)
{
        if (overlay) {
                cpu_read_instr = cpu_read_instr_overlay;
        } else {
                cpu_read_instr = cpu_read_instr_normal;
        }
}

/* Called when the CPU pulses the RESET line */
void    cpu_pulse_reset(void)
{
        /* Restart in the Finder's Special menu relies on this: the ROM only turns on the interrupts it wants, and one left
         * enabled by the old session (VIA timer 2) has no handler yet and would fire for ever. */
        via_reset();
        scc_reset();
}

/* Called when the CPU acknowledges an interrupt */
int     cpu_irq_ack(int level)
{
        (void)level;
        /* Level really means line, so do an ack per device */
	return M68K_INT_ACK_AUTOVECTOR;
}

/* Implementation for the interrupt controller */
void    int_controller_set(unsigned int value)
{
	unsigned int old_pending = g_int_controller_pending;

	g_int_controller_pending |= (1<<value);

	if(old_pending != g_int_controller_pending && value > g_int_controller_highest_int)
	{
		g_int_controller_highest_int = value;
		m68k_set_irq(g_int_controller_highest_int);
	}
}

void    int_controller_clear(unsigned int value)
{
	g_int_controller_pending &= ~(1<<value);

	for(g_int_controller_highest_int = 7;g_int_controller_highest_int > 0;g_int_controller_highest_int--)
		if(g_int_controller_pending & (1<<g_int_controller_highest_int))
			break;

	m68k_set_irq(g_int_controller_highest_int);
}

/* Disassembler */
static void     make_hex(char* buff, unsigned int pc, unsigned int length)
{
	char* ptr = buff;

	for(;length>0;length -= 2)
	{
		sprintf(ptr, "%04x", cpu_read_word_dasm(pc));
		pc += 2;
		ptr += 4;
		if(length > 2)
			*ptr++ = ' ';
	}
}

/* Optional external profiler hook. Built only when PROFILE_INSTR_HOOK
 * is defined; the Bad Apple cycle profiler sets this at startup so it
 * can measure per-tick cycle counts without modifying the player. */
#ifdef PROFILE_INSTR_HOOK
void (*umac_profile_instr_hook)(int pc) = 0;
#endif

void __attribute__((weak)) umac_service_call(void)
{
        m68k_set_reg(M68K_REG_D0, 0xffffffffu);
}

void    FAST_FUNC(cpu_instr_callback)(int pc)          /* runs for every guest instruction: never from the shared flash cache */
{
	static char buff[100];
	static char buff2[100];
	static unsigned int instr_size;
        static int dumped_pc_9274 = 0;
        static int dumped_pc_930c = 0;

#ifdef PROFILE_INSTR_HOOK
        if (umac_profile_instr_hook)
                umac_profile_instr_hook(pc);
#endif

        guest_restore_trap_patch();
        uint16_t opcode = cpu_read_instr(pc);

        if (guest_runtime_diag) {
                /* Instruction counter — prints every 10M instructions to
                 * verify the 68K is actually executing, not stuck. */
                static uint64_t instr_total;
                if (++instr_total % 10000000 == 0) {
                        fprintf(stderr, "INSTR %llu pc=%08x opcode=%04x\n",
                                (unsigned long long)instr_total,
                                (uint32_t)pc, opcode);
                }
        }

        if ((uint32_t)pc == 0x0000930cu) {
                uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                uint32_t target_addr = a0 + 0x0006u;
                uint32_t value = 0;
                static unsigned int tm_fix_log_count;
                static unsigned int tm_load_log_count;

                if (guest_peek_long(target_addr, &value) &&
                    ADR24(value) == 0x00ffffffu &&
                    IS_RAM(target_addr)) {
                        RAM_WR32(CLAMP_RAM_ADDR(target_addr), 0);
                        value = 0;
                        if (tm_fix_log_count < 4) {
                                fprintf(stderr,
                                        "GUEST FIX: treating invalid Time Manager callback %08x at %08x as NIL\n",
                                        0xffffffffu, target_addr);
                                fflush(stderr);
                                tm_fix_log_count++;
                        }
                }

                if (guest_tm_debug && tm_load_log_count < 16) {
                        fprintf(stderr,
                                "GUEST TM LOAD pc=%08x a0=%08x target=%08x value=%08x\n",
                                (uint32_t)pc, a0, target_addr, value);
                        guest_dump_trace(stderr);
                        fflush(stderr);
                        tm_load_log_count++;
                }
        }

        guest_trace_pc[guest_trace_index] = pc;
        guest_trace_opcode[guest_trace_index] = opcode;
        guest_trace_index = (guest_trace_index + 1) % GUEST_TRACE_DEPTH;

        /* A-line trap log: report the first time each A-trap opcode
         * (0xA000..0xAFFF) is executed, plus a per-trap call counter
         * dumped occasionally for sound-related traps so we can see
         * whether the audio test app is actually invoking Sound
         * Manager / SysBeep / direct sound driver routines.
         */
        if ((opcode & 0xf000u) == 0xa000u) {
                if (guest_runtime_diag) {
                        static uint8_t atrap_seen[4096];
                        unsigned int idx = opcode & 0x0fffu;

                        if (!atrap_seen[idx]) {
                                atrap_seen[idx] = 1;
                                fprintf(stderr, "ATRAP first %04x at pc=%08x\n",
                                        opcode, (uint32_t)pc);
                                fflush(stderr);
                        }
                }

                /* Guest→host debug channel: unused A-trap 0xAFF0 is
                 * reserved as "print D0 and A0". Guest code can sprinkle
                 * DC.W $AFF0 to emit a breadcrumb that shows up in the
                 * UART log, regardless of whether any UI / Sound path
                 * is functional. Used by the hand-rolled SysBeep test
                 * app to confirm it actually runs.
                 */
                /* $AFF1: the notebook's settings service (pico-mac src/settings_service.c). Runs once as a NOP. */
                if (opcode == 0xaff1u) {
                        umac_service_call();
                        guest_patch_current_trap_to_nop((uint32_t)pc, opcode);
                }
                if (opcode == 0xaff0u) {
                        extern volatile uint32_t guest_dbg_count;
                        extern volatile uint32_t guest_dbg_last_d0;
                        extern volatile uint32_t guest_dbg_last_a0;
                        extern volatile uint32_t guest_dbg_last_pc;
                        if (IS_RAM(pc))
                                RAM_WR16(CLAMP_RAM_ADDR(pc), 0x4e71u); /* NOP */
                        guest_dbg_count++;
                        guest_dbg_last_d0 = m68k_get_reg(NULL, M68K_REG_D0);
                        guest_dbg_last_a0 = m68k_get_reg(NULL, M68K_REG_A0);
                        guest_dbg_last_pc = (uint32_t)pc;
                }

                /* SysError needs special tracking — capture the
                 * code (D0 low word) into a global so audio.c's
                 * heartbeat can dump it on a clean line that isn't
                 * mangled by the interleaved A-trap firstime prints.
                 */
                if (opcode == 0xa9c9u) {
                        extern volatile uint32_t guest_last_syserror_code;
                        extern volatile uint32_t guest_last_syserror_pc;
                        extern volatile uint32_t guest_syserror_count;
                        uint32_t syserr_code = m68k_get_reg(NULL, M68K_REG_D0) & 0xffffu;
                        guest_last_syserror_code = syserr_code;
                        guest_last_syserror_pc = (uint32_t)pc;
                        guest_syserror_count++;

                        /* dsCoreErr (40) fires once during System 7
                         * boot on the patched Mac Plus ROM — an init
                         * routine probes for a trap the ROM doesn't
                         * have. The alert blocks the desktop until
                         * clicked. Suppress by:
                         *   1. Patching the call site to NOP for
                         *      future visits;
                         *   2. Replacing the already-fetched IR with
                         *      NOP so THIS execution is also skipped.
                         */
                        if (syserr_code == 40) {
                                if (IS_RAM(pc))
                                        RAM_WR16(CLAMP_RAM_ADDR(pc), 0x4e71u);
                                m68k_set_reg(M68K_REG_IR, 0x4e71u);
                        }
                }

                if (opcode == 0xa9c8u) {
                        uint16_t alert_id = guest_current_alert_id();

                        guest_fix_beep_rom_address();

                        if (guest_start_alert_compat(alert_id))
                                guest_patch_current_trap_to_nop((uint32_t)pc, opcode);

                        if (guest_runtime_diag && guest_sound_watch_armed) {
                                guest_sound_watch_armed = 0;
                                guest_sound_watch_sequence++;
                                guest_sound_watch_writes_remaining = 128;
                                guest_log_sound_lowmem_snapshot("before-sysbeep", (uint32_t)pc);
                        }
                }

                if (opcode == 0xa051u || opcode == 0xa052u) {
                        uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0);
                        uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                        uint16_t offset = (uint16_t)(d0 & 0xffffu);
                        uint16_t size = (uint16_t)(d0 >> 16);
                        uint8_t write_buf[8] = {0};

                        if (opcode == 0xa052u &&
                            (unsigned int)offset + (unsigned int)size <= RTC_PRAM_SIZE) {
                                for (uint16_t i = 0; i < size; i++) {
                                        uint8_t value = 0;

                                        if (!guest_peek_byte(a0 + i, &value)) {
                                                break;
                                        }
                                        if (i < sizeof(write_buf))
                                                write_buf[i] = value;
                                        rtc_pram[offset + i] = value;
                                }
                        }

                        if (guest_runtime_diag &&
                            opcode == 0xa052u &&
                            (unsigned int)offset + (unsigned int)size <= RTC_PRAM_SIZE &&
                            size <= 8u) {
                                fprintf(stderr,
                                        "XPRAM WRITE pc=%08x off=%04x size=%u data=",
                                        (uint32_t)pc, offset, (unsigned int)size);
                                for (uint16_t i = 0; i < size; i++)
                                        fprintf(stderr, "%02x", write_buf[i]);
                                fprintf(stderr, "\n");
                                fflush(stderr);
                                if (offset == 0x007cu)
                                        guest_sound_watch_armed = 1;
                        }
                }
        }

        if (!guest_tm_debug && !disassemble)
                return;

        if (guest_tm_debug && !dumped_pc_9274 && (uint32_t)pc == 0x00009274u) {
                uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0);
                uint32_t d1 = m68k_get_reg(NULL, M68K_REG_D1);
                uint32_t d2 = m68k_get_reg(NULL, M68K_REG_D2);
                uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                uint32_t a1 = m68k_get_reg(NULL, M68K_REG_A1);
                uint32_t a2 = m68k_get_reg(NULL, M68K_REG_A2);
                uint32_t sp = m68k_get_reg(NULL, M68K_REG_SP);
                fprintf(stderr,
                        "GUEST PROBE pc=00009274 move.l d2,(a0) D0=%08x D1=%08x D2=%08x A0=%08x A1=%08x A2=%08x SP=%08x ADR24(A0)=%06x\n",
                        d0, d1, d2, a0, a1, a2, sp, ADR24(a0));
                guest_dump_stack(stderr, sp);
                fflush(stderr);
                dumped_pc_9274 = 1;
        }

        if (guest_tm_debug && !dumped_pc_930c && (uint32_t)pc == 0x0000930cu) {
                uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                uint32_t target_addr = a0 + 0x0006u;
                uint32_t value = 0;
                int ok = guest_peek_long(target_addr, &value);

                fprintf(stderr,
                        "GUEST PROBE pc=0000930c move.l 0x0006(a0),d0 A0=%08x ADR24(A0)=%06x target=%08x ADR24(target)=%06x value=%08x readable=%d\n",
                        a0, ADR24(a0), target_addr, ADR24(target_addr), value, ok);
                if (ok && value == 0xffffffffu && IS_RAM(target_addr)) {
                        RAM_WR32(CLAMP_RAM_ADDR(target_addr), 0);
                        fprintf(stderr,
                                "GUEST PATCH cleared invalid Time Manager callback at %08x\n",
                                target_addr);
                }
                fflush(stderr);
                dumped_pc_930c = 1;
        }

        if (guest_tm_debug && ((uint32_t)pc == 0x00401f9cu || (uint32_t)pc == 0x00401fb4u)) {
                static int dumped_trap_dispatch = 0;
                uint32_t a2 = m68k_get_reg(NULL, M68K_REG_A2);

                if (!dumped_trap_dispatch && ADR24(a2) >= 0x00009000u && ADR24(a2) < 0x00009400u) {
                        uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0);
                        uint32_t d1 = m68k_get_reg(NULL, M68K_REG_D1);
                        uint32_t d2 = m68k_get_reg(NULL, M68K_REG_D2);
                        uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                        uint32_t a1 = m68k_get_reg(NULL, M68K_REG_A1);
                        uint32_t sp = m68k_get_reg(NULL, M68K_REG_SP);

                        fprintf(stderr,
                                "GUEST PROBE trap-dispatch pc=%08x D0=%08x D1=%08x D2=%08x A0=%08x A1=%08x A2=%08x SP=%08x\n",
                                (uint32_t)pc, d0, d1, d2, a0, a1, a2, sp);
                        guest_dump_stack(stderr, sp);
                        fflush(stderr);
                        dumped_trap_dispatch = 1;
                }
        }

        if (!disassemble)
                return;

	instr_size = m68k_disassemble(buff, pc, M68K_CPU_TYPE_68000);
	make_hex(buff2, pc, instr_size);
	MDBG("E %03x: %-20s: %s\n", pc, buff2, buff);
	fflush(stdout);
}

int     umac_init(void *ram_base, void *rom_base, disc_descr_t discs[DISC_NUM_DRIVES])
{
        _ram_base = ram_base;
        _rom_base = rom_base;

#if UMAC_FAST
        if ((uint8_t *)ram_base != UMAC_RAM) {
                printf("umac: RAM at %p, built for %p\n", ram_base, (void *)UMAC_RAM);
                for (;;)
                        ;
        }
#endif
        umac_fast_update();
	m68k_init();
	m68k_set_cpu_type(M68K_CPU_TYPE_68000);
	m68k_pulse_reset();

        struct via_cb vcb = { .ra_change = via_ra_changed,
                              .rb_change = via_rb_changed,
                              .ra_in = via_ra_in,
                              .rb_in = via_rb_in,
                              .sr_tx = via_sr_tx,
                              .irq_set = via_irq_set,
        };
        via_init(&vcb);
        rtc_init();
        struct scc_cb scb = { .irq_set = scc_irq_set,
                              .tx_space = serial_cb.tx_space,
                              .tx = serial_cb.tx,
                              .rx_avail = serial_cb.rx_avail,
                              .rx = serial_cb.rx,
        };
        scc_init(&scb);
        disc_init(discs);

        return 0;
}

void    umac_opt_disassemble(int enable)
{
        disassemble = enable;
}

void    umac_get_sound_state(int *enabled, int *page2, uint8_t *volume)
{
        if (enabled)
                *enabled = sound_enabled;
        if (page2)
                *page2 = sound_page2;
        if (volume)
                *volume = sound_volume;
}

#define MOUSE_BASE_PENDING_PIX  30
#define MOUSE_PENDING_SCALE_NUM (DISP_WIDTH + DISP_HEIGHT)
#define MOUSE_PENDING_SCALE_DEN (512 + 342)
#define MOUSE_SCALED_PENDING_PIX \
        ((MOUSE_BASE_PENDING_PIX * MOUSE_PENDING_SCALE_NUM + (MOUSE_PENDING_SCALE_DEN / 2)) / MOUSE_PENDING_SCALE_DEN)
#if MOUSE_SCALED_PENDING_PIX < MOUSE_BASE_PENDING_PIX
#define MOUSE_MAX_PENDING_PIX   MOUSE_BASE_PENDING_PIX
#else
#define MOUSE_MAX_PENDING_PIX   MOUSE_SCALED_PENDING_PIX
#endif
#if DISP_WIDTH != 512 || DISP_HEIGHT != 342
#define MOUSE_USE_DIRECT_POSITION 1
#else
#define MOUSE_USE_DIRECT_POSITION 0
#endif
#define LM_ROM85               0x028eu
#define LM_MTEMP               0x0828u
#define LM_RAWMOUSE            0x082cu
#define LM_CRSR_NEW_COUPLE     0x08ceu

static int pending_mouse_deltax = 0;
static int pending_mouse_deltay = 0;
static int guest_mouse_x = DISP_WIDTH / 2;
static int guest_mouse_y = DISP_HEIGHT / 2;
static int guest_mouse_position_valid = 0;
static uint32_t pending_disc_eject_mask = 0;

static int abs_i(int value)
{
        return value < 0 ? -value : value;
}

static int clamp_range_i(int value, int min_value, int max_value)
{
        if (value < min_value)
                return min_value;
        if (value > max_value)
                return max_value;
        return value;
}

/* The pointer is written straight into the Mac's low memory, so it must wait until the ROM has finished testing that
 * memory: a movement during the test changes the pattern and the ROM stops with a Sad Mac (03FFFF).  The ROM sets ROM85
 * ($028E) to $7FFF when it fills in its variables after the test; the test patterns (6DB6.., DB6D.., B6DB.., FFFF) never
 * match it.
 */
int     umac_ram_test_done(void)
{
        return !overlay && RAM_RD16(LM_ROM85) == 0x7fffu;
}

static int mouse_direct_position_active(void)
{
        return MOUSE_USE_DIRECT_POSITION && umac_ram_test_done();
}

static void mouse_direct_sync_from_lowmem(void)
{
        int x;
        int y;

        if (!mouse_direct_position_active())
                return;

        y = (int16_t)RAM_RD16(LM_RAWMOUSE);
        x = (int16_t)RAM_RD16(LM_RAWMOUSE + 2u);

        guest_mouse_x = clamp_range_i(x, 0, DISP_WIDTH - 1);
        guest_mouse_y = clamp_range_i(y, 0, DISP_HEIGHT - 1);
        guest_mouse_position_valid = 1;
}

static void mouse_direct_write_lowmem(void)
{
        if (!mouse_direct_position_active())
                return;

        RAM_WR16(LM_RAWMOUSE, (uint16_t)guest_mouse_y);
        RAM_WR16(LM_RAWMOUSE + 2u, (uint16_t)guest_mouse_x);
        RAM_WR16(LM_MTEMP, (uint16_t)guest_mouse_y);
        RAM_WR16(LM_MTEMP + 2u, (uint16_t)guest_mouse_x);
        RAM_WR16(LM_CRSR_NEW_COUPLE, 0xffffu);
}

static void mouse_direct_move(int deltax, int deltay)
{
        if (!mouse_direct_position_active())
                return;

        if (!guest_mouse_position_valid)
                mouse_direct_sync_from_lowmem();

        guest_mouse_x = clamp_range_i(guest_mouse_x + deltax, 0, DISP_WIDTH - 1);
        guest_mouse_y = clamp_range_i(guest_mouse_y - deltay, 0, DISP_HEIGHT - 1);
        mouse_direct_write_lowmem();
}

static int scale_to_limit(int value, int max_abs)
{
        int64_t scaled;

        if (max_abs <= MOUSE_MAX_PENDING_PIX)
                return value;

        scaled = (int64_t)value * MOUSE_MAX_PENDING_PIX;
        if (scaled >= 0) {
                scaled = (scaled + (max_abs / 2)) / max_abs;
                if (scaled == 0 && value != 0)
                        scaled = 1;
        } else {
                scaled = -(((-scaled) + (max_abs / 2)) / max_abs);
                if (scaled == 0 && value != 0)
                        scaled = -1;
        }

        return (int)scaled;
}

/* Provide mouse input (movement, button) data.
 *
 * X is positive going right; Y is positive going upwards.
 */
void    umac_mouse(int deltax, int deltay, int button)
{
        if (mouse_direct_position_active()) {
                pending_mouse_deltax = 0;
                pending_mouse_deltay = 0;
                mouse_direct_move(deltax, deltay);
                via_mouse_pressed = button;
                return;
        }
        if (MOUSE_USE_DIRECT_POSITION) {
                /* Mac still starting: drop the movement, and read the pointer back from the Mac once it is up */
                guest_mouse_position_valid = 0;
                via_mouse_pressed = button;
                return;
        }

        int next_dx = pending_mouse_deltax + deltax;
        int next_dy = pending_mouse_deltay + deltay;
        int max_abs = abs_i(next_dx);

        if (abs_i(next_dy) > max_abs)
                max_abs = abs_i(next_dy);

        /* Preserve direction under backlog pressure instead of clipping each axis
         * independently, which bends straight motion into diagonals.
         */
        pending_mouse_deltax = scale_to_limit(next_dx, max_abs);
        pending_mouse_deltay = scale_to_limit(next_dy, max_abs);

        /* FIXME: The movement might take a little time, but this
         * posts the button status immediately.  Probably OK, but the
         * mismatch might be perceptible.
         */
        via_mouse_pressed = button;
}

static void     mouse_tick(void)
{
        if (mouse_direct_position_active())
                return;

        /* Periodically, check if the mouse X/Y deltas are non-zero.
         * If a movement is required, encode one step in X and/or Y
         * and deduct from the pending delta.
         *
         * The step ultimately posts an SCC IRQ, so we _don't_ try to
         * make any more steps while an IRQ is currently pending.
         * (Currently, that means a previous step's DCD IRQ event
         * hasn't yet been consumed by the OS handler.  In future, if
         * SCC is extended with other IRQ types, then just checking
         * the IRQ status is technically too crude, but should still
         * be fine given the timeframes.)
         */
        if (pending_mouse_deltax == 0 && pending_mouse_deltay == 0)
                return;

        if (scc_irq_state == 1)
                return;

        static int old_dcd_a = 0;
        static int old_dcd_b = 0;

        /* Mouse X/Y quadrature signals are wired to:
         *  VIA Port B[4] & SCC DCD_A for X
         *  VIA Port B[5] & SCC DCD_B for Y
         *
         * As VIA mouse signals aren't sampled until IRQ, can do this
         * in one step, toggling existing DCD states and setting VIA
         * either equal or opposite to DCD:
         */
        int dcd_a = old_dcd_a;
        int dcd_b = old_dcd_b;
        int deltax = pending_mouse_deltax;
        int deltay = pending_mouse_deltay;
        uint8_t qb = via_quadbits;

        if (deltax) {
                dcd_a = !dcd_a;
                qb = (qb & ~0x10) | ((deltax < 0) == dcd_a ? 0x10 : 0);
                pending_mouse_deltax += (deltax > 0) ? -1 : 1;
                MDBG("  px %d, oldpx %d", pending_mouse_deltax, deltax);
        }

        if (deltay) {
                dcd_b = !dcd_b;
                qb = (qb & ~0x20) | ((deltay < 0) == dcd_b ? 0x20 : 0);
                pending_mouse_deltay += (deltay > 0) ? -1 : 1;
                MDBG("  py %d, oldpy %d", pending_mouse_deltay, deltay);
        }
        MDBG("\n");

        via_quadbits = qb;
        old_dcd_a = dcd_a;
        old_dcd_b = dcd_b;
        scc_set_dcd(dcd_a, dcd_b);
}

void    umac_reset(void)
{
        overlay = 1;
        umac_fast_update();
        guest_mouse_position_valid = 0;
        m68k_pulse_reset();
}

/* Called by the disc code when an eject op happens. */
void    umac_disc_ejected(int drive_index)
{
        if (drive_index >= 0 && drive_index < 32)
                pending_disc_eject_mask |= 1u << drive_index;
}

uint32_t umac_disc_consume_eject_mask(void)
{
        uint32_t mask = pending_disc_eject_mask;

        pending_disc_eject_mask = 0;
        return mask;
}

/* Run the emulator for about a frame.
 * Returns 0 for not-done, 1 when an exit/done condition arises.
 */
uint64_t umac_get_global_time_us(void)
{
        return global_time_us;
}

/* Run the CPU for some more cycles without moving the Mac's clock. For a host that is ahead of real time and
 * would otherwise sleep: the Mac just gets more done in that tick. Same fault return as umac_loop(). */
volatile uint32_t umac_extra_kcycles;
void    umac_run_extra(uint32_t cycles)
{
        if (setjmp(main_loop_jb))
                return;
        m68k_execute(cycles);
        umac_extra_kcycles += cycles >> 10;
}

int     umac_loop(void)
{
        uint32_t us;

        setjmp(main_loop_jb);
        debug_guest_pc = m68k_get_reg(NULL, M68K_REG_PC);
        debug_guest_sr = m68k_get_reg(NULL, M68K_REG_SR);
        debug_guest_a7 = m68k_get_reg(NULL, M68K_REG_A7);

        us = via_next_event_us(via_debug_timer_write_count() ? UMAC_TIMER_EXECLOOP_QUANTUM :
                                                        UMAC_EXECLOOP_QUANTUM);
        if (!us)
                us = 1;
        /* UMAC_SLOWDOWN can be set at build time to simulate a slower
         * host emulator (reduces effective 68k MIPS by that factor).
         * Useful for reproducing hardware-side audio stutter locally
         * where the RP2350's per-instruction budget is tighter than a
         * Pi 5 host. */
        m68k_execute((us * (uint32_t)umac_speed_x16) >> 4);
        global_time_us += us;

        // Device polling
        via_tick(global_time_us);
        mouse_tick();
        kbd_check_work();
        disc_poll();
        scc_poll();

	return sim_done;
}
