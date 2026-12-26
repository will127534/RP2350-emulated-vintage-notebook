/* Virtual board core: time, the board lock, cores as threads, IRQ delivery, sync primitives, logging and the
 * run report. See sim.h. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"
#include "sim_piodma.h"

#include "pico.h"
#include "pico/time.h"
#include "pico/sync.h"
#include "pico/multicore.h"
#include "hardware/irq.h"
#include "hardware/sync.h"

/* ------------------------------------------------------------------ time */
static LARGE_INTEGER qpc_freq, qpc_start;

void sim_time_init(void)
{
        QueryPerformanceFrequency(&qpc_freq);
        QueryPerformanceCounter(&qpc_start);
        timeBeginPeriod(1);
}

uint64_t sim_now_ns(void)
{
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        uint64_t ticks = (uint64_t)(now.QuadPart - qpc_start.QuadPart);
        return (ticks / (uint64_t)qpc_freq.QuadPart) * 1000000000ull +
               ((ticks % (uint64_t)qpc_freq.QuadPart) * 1000000000ull) / (uint64_t)qpc_freq.QuadPart;
}

uint64_t time_us_64(void)
{
        return sim_now_ns() / 1000u;
}

/* ------------------------------------------------------------------ lock */
static CRITICAL_SECTION board_lock;
static CRITICAL_SECTION log_lock;

void sim_lock_init(void)
{
        InitializeCriticalSectionAndSpinCount(&board_lock, 4000);
        InitializeCriticalSection(&log_lock);
}
void sim_lock(void) { EnterCriticalSection(&board_lock); }
void sim_unlock(void) { LeaveCriticalSection(&board_lock); }

/* ------------------------------------------------------------------ logging and report */
static FILE *log_file;
static char out_dir[1024] = "sim_out";

#define MAX_RESULTS 512
struct result { char component[32]; char key[64]; char text[400]; unsigned count; };
static struct result fails[MAX_RESULTS];
static unsigned nfails;
static struct result notes[MAX_RESULTS];
static unsigned nnotes;

void sim_set_out_dir(const char *dir)
{
        snprintf(out_dir, sizeof(out_dir), "%s", dir);
        CreateDirectoryA(out_dir, NULL);
        char path[1100];
        snprintf(path, sizeof(path), "%s/sim.log", out_dir);
        log_file = fopen(path, "w");
}

const char *sim_out_dir(void) { return out_dir; }

static void vlog_line(const char *component, const char *prefix, const char *fmt, va_list ap)
{
        char buf[1024];
        vsnprintf(buf, sizeof(buf), fmt, ap);
        size_t n = strlen(buf);
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
                buf[--n] = 0;
        EnterCriticalSection(&log_lock);
        if (log_file) {
                fprintf(log_file, "%10.6f %-8s %s%s\n", sim_now_ns() / 1e9, component, prefix, buf);
                fflush(log_file);
        }
        LeaveCriticalSection(&log_lock);
}

void sim_log(const char *component, const char *fmt, ...)
{
        va_list ap;
        va_start(ap, fmt);
        vlog_line(component, "", fmt, ap);
        va_end(ap);
}

void sim_fail(const char *component, const char *fmt, ...)
{
        char text[400];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
        EnterCriticalSection(&log_lock);
        for (unsigned i = 0; i < nfails; i++) {
                /* the same message again: count it (first 48 chars decide "same") */
                if (!strcmp(fails[i].component, component) && !strncmp(fails[i].text, text, 48)) {
                        fails[i].count++;
                        LeaveCriticalSection(&log_lock);
                        return;
                }
        }
        if (nfails < MAX_RESULTS) {
                struct result *r = &fails[nfails++];
                snprintf(r->component, sizeof(r->component), "%s", component);
                snprintf(r->text, sizeof(r->text), "%s", text);
                r->count = 1;
        }
        LeaveCriticalSection(&log_lock);
        sim_log(component, "FAIL %s", text);
        fprintf(stderr, "[sim] FAIL %s: %s\n", component, text);
}

void sim_note(const char *component, const char *key, const char *fmt, ...)
{
        char text[400];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
        EnterCriticalSection(&log_lock);
        struct result *r = NULL;
        for (unsigned i = 0; i < nnotes; i++)
                if (!strcmp(notes[i].component, component) && !strcmp(notes[i].key, key))
                        r = &notes[i];
        if (!r && nnotes < MAX_RESULTS)
                r = &notes[nnotes++];
        if (r) {
                snprintf(r->component, sizeof(r->component), "%s", component);
                snprintf(r->key, sizeof(r->key), "%s", key);
                snprintf(r->text, sizeof(r->text), "%s", text);
                r->count++;
        }
        LeaveCriticalSection(&log_lock);
}

static void json_str(FILE *f, const char *s)
{
        fputc('"', f);
        for (; *s; s++) {
                if (*s == '"' || *s == '\\')
                        fputc('\\', f), fputc(*s, f);
                else if ((unsigned char)*s < 0x20)
                        fprintf(f, "\\u%04x", *s);
                else
                        fputc(*s, f);
        }
        fputc('"', f);
}

void sim_write_report(const char *status)
{
        char path[1100];
        snprintf(path, sizeof(path), "%s/report.json", out_dir);
        FILE *f = fopen(path, "w");
        if (!f)
                return;
        EnterCriticalSection(&log_lock);
        fprintf(f, "{\n  \"status\": ");
        json_str(f, status);
        fprintf(f, ",\n  \"sim_seconds\": %.3f,\n  \"failures\": [\n", sim_now_ns() / 1e9);
        for (unsigned i = 0; i < nfails; i++) {
                fprintf(f, "    {\"component\": ");
                json_str(f, fails[i].component);
                fprintf(f, ", \"count\": %u, \"text\": ", fails[i].count);
                json_str(f, fails[i].text);
                fprintf(f, "}%s\n", i + 1 < nfails ? "," : "");
        }
        fprintf(f, "  ],\n  \"notes\": [\n");
        for (unsigned i = 0; i < nnotes; i++) {
                fprintf(f, "    {\"component\": ");
                json_str(f, notes[i].component);
                fprintf(f, ", \"key\": ");
                json_str(f, notes[i].key);
                fprintf(f, ", \"value\": ");
                json_str(f, notes[i].text);
                fprintf(f, "}%s\n", i + 1 < nnotes ? "," : "");
        }
        fprintf(f, "  ]\n}\n");
        LeaveCriticalSection(&log_lock);
        fclose(f);
}

unsigned sim_fail_count(void) { return nfails; }

void sim_panic(const char *fmt, ...)
{
        char text[400];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
        sim_fail("panic", "%s", text);
        fflush(stdout);
        sim_finish("panic");
        ExitProcess(3);
}

void panic(const char *fmt, ...)
{
        char text[400];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
        sim_panic("firmware panic: %s", text);
}

/* ------------------------------------------------------------------ cores and IRQs */
static __thread int tls_core = -1;
static __thread int tls_irq_disabled;
static __thread int tls_in_isr;

static irq_handler_t irq_handlers[64];
static volatile uint64_t irq_enabled[2];
static volatile uint64_t irq_pending;

void sim_set_thread_core(int core) { tls_core = core; }
int sim_core_num(void) { return tls_core; }
uint get_core_num(void) { return tls_core < 0 ? 0u : (uint)tls_core; }

void sim_irq_raise(unsigned irq)
{
        if (irq < 64)
                __atomic_or_fetch(&irq_pending, 1ull << irq, __ATOMIC_SEQ_CST);
}

static void deliver_irqs(void)
{
        int c = tls_core;
        if (c < 0 || c > 1 || tls_in_isr || tls_irq_disabled)
                return;
        uint64_t p = __atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST) & irq_enabled[c];
        while (p) {
                unsigned irq = (unsigned)__builtin_ctzll(p);
                p &= p - 1;
                uint64_t bit = 1ull << irq;
                if (!(__atomic_fetch_and(&irq_pending, ~bit, __ATOMIC_SEQ_CST) & bit))
                        continue;       /* another core took it */
                irq_handler_t h = irq_handlers[irq];
                bool is_dma = irq >= DMA_IRQ_0 && irq <= DMA_IRQ_3;
                if (is_dma) {
                        sim_lock();
                        bool lvl = sim_dma_irq_pending(irq);   /* also snapshots the channels being served */
                        sim_unlock();
                        if (!lvl)
                                continue;
                }
                if (!h) {
                        sim_fail("irq", "IRQ %u enabled on core %d without a handler", irq, c);
                        continue;
                }
                tls_in_isr = 1;
                h();
                tls_in_isr = 0;
                if (is_dma) {
                        sim_lock();
                        sim_dma_isr_done(irq);
                        bool again = sim_dma_irq_pending(irq);
                        sim_unlock();
                        if (again)
                                sim_irq_raise(irq);     /* level-triggered */
                }
        }
}

void sim_hw_access(void)
{
        sim_lock();
        sim_gpio_sync_regs();
        sim_periph_sync_regs();
        sim_dma_sync_regs();
        sim_unlock();
        deliver_irqs();
}

void tight_loop_contents(void)
{
        sim_hw_access();
        static __thread unsigned spins;
        if ((++spins & 0x3ffu) == 0)
                SwitchToThread();       /* busy loops on two cores and the hw thread share the PC */
}

void irq_set_exclusive_handler(uint num, irq_handler_t handler)
{
        if (num >= 64)
                return;
        if (irq_handlers[num] && irq_handlers[num] != handler)
                sim_fail("irq", "irq_set_exclusive_handler(%u): a handler is already installed", num);
        irq_handlers[num] = handler;
}
void irq_add_shared_handler(uint num, irq_handler_t handler, uint8_t order) { (void)order; irq_handlers[num] = handler; }
void irq_remove_handler(uint num, irq_handler_t handler) { if (irq_handlers[num] == handler) irq_handlers[num] = NULL; }
irq_handler_t irq_get_exclusive_handler(uint num) { return irq_handlers[num]; }
void irq_set_enabled(uint num, bool enabled)
{
        int c = tls_core < 0 ? 0 : tls_core;
        if (enabled)
                __atomic_or_fetch(&irq_enabled[c], 1ull << num, __ATOMIC_SEQ_CST);
        else
                __atomic_and_fetch(&irq_enabled[c], ~(1ull << num), __ATOMIC_SEQ_CST);
        sim_log("irq", "core %d IRQ %u %s", c, num, enabled ? "enabled" : "disabled");
}
bool irq_is_enabled(uint num) { int c = tls_core < 0 ? 0 : tls_core; return (irq_enabled[c] >> num) & 1u; }
void irq_set_priority(uint num, uint8_t p) { (void)num; (void)p; }
void irq_set_pending(uint num) { sim_irq_raise(num); }
void irq_clear(uint num) { __atomic_and_fetch(&irq_pending, ~(1ull << num), __ATOMIC_SEQ_CST); }

uint32_t save_and_disable_interrupts(void)
{
        uint32_t prev = (uint32_t)tls_irq_disabled;
        tls_irq_disabled = 1;
        return prev;
}

void restore_interrupts(uint32_t status)
{
        tls_irq_disabled = (int)status;
        if (!status)
                deliver_irqs();
}

/* spin locks / critical sections / mutexes */
static spin_lock_t spin_locks[32];
spin_lock_t *spin_lock_instance(uint n) { return &spin_locks[n & 31u]; }
uint spin_lock_claim_unused(bool required) { static uint next = 16; (void)required; return next++ & 31u; }
void spin_lock_unsafe_blocking(spin_lock_t *lock)
{
        while (__atomic_exchange_n(lock, 1u, __ATOMIC_ACQUIRE))
                SwitchToThread();
}
void spin_unlock_unsafe(spin_lock_t *lock) { __atomic_store_n(lock, 0u, __ATOMIC_RELEASE); }
uint32_t spin_lock_blocking(spin_lock_t *lock)
{
        uint32_t s = save_and_disable_interrupts();
        spin_lock_unsafe_blocking(lock);
        return s;
}
void spin_unlock(spin_lock_t *lock, uint32_t saved) { spin_unlock_unsafe(lock); restore_interrupts(saved); }

void critical_section_init(critical_section_t *cs) { cs->lock = 0; cs->save = 0; }
void critical_section_init_with_lock_num(critical_section_t *cs, uint n) { (void)n; critical_section_init(cs); }
void critical_section_enter_blocking(critical_section_t *cs) { cs->save = spin_lock_blocking(&cs->lock); }
void critical_section_exit(critical_section_t *cs) { spin_unlock(&cs->lock, cs->save); }
void critical_section_deinit(critical_section_t *cs) { (void)cs; }

void mutex_init(mutex_t *m) { m->owner = -1; m->lock = 0; }
bool mutex_try_enter(mutex_t *m, uint32_t *owner_out)
{
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&m->lock, &expected, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                m->owner = (int)get_core_num();
                return true;
        }
        if (owner_out)
                *owner_out = (uint32_t)m->owner;
        return false;
}
void mutex_enter_blocking(mutex_t *m) { while (!mutex_try_enter(m, NULL)) tight_loop_contents(); }
bool mutex_try_enter_block_until(mutex_t *m, absolute_time_t until)
{
        while (!mutex_try_enter(m, NULL)) {
                if (time_us_64() >= until)
                        return false;
                tight_loop_contents();
        }
        return true;
}
void mutex_exit(mutex_t *m) { m->owner = -1; __atomic_store_n(&m->lock, 0u, __ATOMIC_RELEASE); }

/* ------------------------------------------------------------------ sleeping */
void sim_sleep_ns(uint64_t ns)
{
        uint64_t end = sim_now_ns() + ns;
        for (;;) {
                sim_hw_access();
                uint64_t now = sim_now_ns();
                if (now >= end)
                        break;
                uint64_t left = end - now;
                if (left > 3000000u)
                        Sleep(1);
                else
                        SwitchToThread();
        }
}

void sleep_us(uint64_t us) { sim_sleep_ns(us * 1000u); }
void sleep_ms(uint32_t ms) { sim_sleep_ns((uint64_t)ms * 1000000u); }
void sleep_until(absolute_time_t t) { uint64_t now = time_us_64(); if (t > now) sleep_us(t - now); }
void busy_wait_us(uint64_t us)
{
        uint64_t end = sim_now_ns() + us * 1000u;
        while (sim_now_ns() < end)
                tight_loop_contents();
}
void busy_wait_us_32(uint32_t us) { busy_wait_us(us); }
void busy_wait_ms(uint32_t ms) { busy_wait_us((uint64_t)ms * 1000u); }
void watchdog_reboot(uint32_t pc, uint32_t sp, uint32_t delay_ms)
{
        (void)pc; (void)sp; (void)delay_ms;
        sim_log("core", "watchdog_reboot() called: the firmware asked for a reboot");
        sim_finish("firmware watchdog_reboot");
}
void busy_wait_at_least_cycles(uint32_t minimum_cycles)
{
        /* At the modelled clk_sys; bit-banged SIO timing is host-timed and only indicative (README, known limits). */
        uint32_t hz = sim_clk_sys_hz();
        uint64_t end = sim_now_ns() + ((uint64_t)minimum_cycles * 1000000000u + (hz ? hz : 1u) - 1u) / (hz ? hz : 1u);
        while (sim_now_ns() < end)
                tight_loop_contents();
}
void busy_wait_until(absolute_time_t t) { while (time_us_64() < t) tight_loop_contents(); }
bool time_reached(absolute_time_t t) { sim_hw_access(); return time_us_64() >= t; }

/* ------------------------------------------------------------------ multicore */
static HANDLE core1_thread;
static void (*core1_entry)(void);
static volatile int core1_running;

#define FIFO_DEPTH 8
static volatile uint32_t fifo[2][FIFO_DEPTH];          /* fifo[c] = data written by core c */
static volatile unsigned fifo_head[2], fifo_tail[2];

static DWORD WINAPI core1_main_thread(LPVOID arg)
{
        (void)arg;
        sim_set_thread_core(1);
        sim_log("core", "core 1 started");
        core1_entry();
        sim_log("core", "core 1 entry returned");
        core1_running = 0;
        return 0;
}

void multicore_reset_core1(void)
{
        if (core1_running) {
                sim_fail("core", "multicore_reset_core1 while core 1 is running: not supported by the simulator");
                return;
        }
        fifo_head[0] = fifo_tail[0] = fifo_head[1] = fifo_tail[1] = 0;
        sim_log("core", "core 1 reset");
}

void multicore_launch_core1(void (*entry)(void))
{
        if (core1_running) {
                sim_fail("core", "multicore_launch_core1 while core 1 is already running");
                return;
        }
        core1_entry = entry;
        core1_running = 1;
        core1_thread = CreateThread(NULL, 8u << 20, core1_main_thread, NULL, 0, NULL);
}

bool multicore_fifo_wready(void) { int c = (int)get_core_num(); return fifo_head[c] - fifo_tail[c] < FIFO_DEPTH; }
bool multicore_fifo_rvalid(void) { int o = 1 - (int)get_core_num(); return fifo_head[o] != fifo_tail[o]; }
void multicore_fifo_push_blocking(uint32_t v)
{
        int c = (int)get_core_num();
        while (!multicore_fifo_wready())
                tight_loop_contents();
        fifo[c][fifo_head[c] % FIFO_DEPTH] = v;
        __sync_synchronize();
        fifo_head[c]++;
}
uint32_t multicore_fifo_pop_blocking(void)
{
        int o = 1 - (int)get_core_num();
        while (!multicore_fifo_rvalid())
                tight_loop_contents();
        uint32_t v = fifo[o][fifo_tail[o] % FIFO_DEPTH];
        __sync_synchronize();
        fifo_tail[o]++;
        return v;
}
void multicore_fifo_drain(void) { int o = 1 - (int)get_core_num(); fifo_tail[o] = fifo_head[o]; }
