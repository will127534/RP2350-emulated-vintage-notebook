/*
 * RP2350 QMI PSRAM setup/support adapted from MicroPython RP2 PSRAM support.
 */

#include "hardware/clocks.h"
#include "hardware/regs/addressmap.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/sync.h"

#include "rp2_psram.h"

#ifndef PICO_UMAC_PSRAM_TARGET_SCK_HZ
#define PICO_UMAC_PSRAM_TARGET_SCK_HZ 100000000u
#endif

#ifndef PICO_UMAC_FLASH_TARGET_SCK_HZ
#define PICO_UMAC_FLASH_TARGET_SCK_HZ 100000000u
#endif

/*
 * QMI uses an integer divider. The calibrated production point is 300 MHz
 * clk_sys with flash/PSRAM divider 3 (100 MHz). Divider 2 fails at 300 MHz,
 * and 250 MHz / divider 2 also fails once flash/XIP pressure is included.
 */
#define QMI_TARGET_SCK_HZ       ((uint32_t)PICO_UMAC_PSRAM_TARGET_SCK_HZ)
#define QMI_FLASH_TARGET_SCK_HZ ((uint32_t)PICO_UMAC_FLASH_TARGET_SCK_HZ)
#define QMI_DIRECT_TARGET_HZ    25000000u
#define QMI_REF_SYS_HZ          250000000u
#define QMI_REF_PSRAM_MAXSEL    15u
#define QMI_REF_PSRAM_MINDESEL  5u

/* A board header may set PICO_UMAC_PSRAM_TCEM_NS (the part's maximum CS low time) to have MAX_SELECT computed
 * from it, rounded down, instead of scaled from the 15-unit reference (vintage_notebook_rp2350b: ISSI
 * IS66WVS16M8FBLL tCEM 4 us up to 85 C, DS rev A p.29). MAX_SELECT counts units of 64 clk_sys cycles. */

static uint32_t psram_target_sck_hz_value = QMI_TARGET_SCK_HZ;
static uint32_t psram_clkdiv_value;

static uint32_t qmi_clkdiv_for_target(uint32_t sys_hz, uint32_t target_hz)
{
        uint32_t clkdiv = (sys_hz + target_hz - 1u) / target_hz;

        if (clkdiv < 1u)
                clkdiv = 1u;
        if (clkdiv > 255u)
                clkdiv = 255u;
        return clkdiv;
}

static uint32_t psram_clamp_clkdiv(uint32_t clkdiv)
{
        if (clkdiv < 1u)
                clkdiv = 1u;
        if (clkdiv > 255u)
                clkdiv = 255u;
        return clkdiv;
}

uint32_t psram_target_sck_hz(void)
{
        return psram_target_sck_hz_value;
}

uint32_t psram_effective_sck_hz(void)
{
        uint32_t sys_hz = clock_get_hz(clk_sys);
        uint32_t clkdiv = psram_clkdiv_value;

        if (!clkdiv)
                clkdiv = qmi_clkdiv_for_target(sys_hz, psram_target_sck_hz_value);
        return sys_hz / clkdiv;
}

uint32_t psram_effective_sck_hz_for_divider(uint32_t sys_hz, uint32_t clkdiv)
{
        clkdiv = psram_clamp_clkdiv(clkdiv);
        return sys_hz / clkdiv;
}

uint32_t psram_current_clkdiv(void)
{
        return psram_clkdiv_value;
}

static uint32_t qmi_scale_cycles_ceil(uint32_t sys_hz, uint32_t ref_sys_hz,
                                      uint32_t ref_cycles, uint32_t max_cycles)
{
        uint64_t scaled = (uint64_t)sys_hz * ref_cycles + ref_sys_hz - 1u;

        scaled /= ref_sys_hz;
        if (scaled < 1u)
                scaled = 1u;
        if (scaled > max_cycles)
                scaled = max_cycles;
        return (uint32_t)scaled;
}

void __no_inline_not_in_flash_func(psram_prepare_flash_qmi_for_sys_clock)(uint32_t sys_hz)
{
        uint32_t clkdiv = qmi_clkdiv_for_target(sys_hz, QMI_FLASH_TARGET_SCK_HZ);
        uint32_t rxdelay = clkdiv > 7u ? 7u : clkdiv;
        uint32_t timing = qmi_hw->m[0].timing;

        timing &= ~(QMI_M0_TIMING_RXDELAY_BITS | QMI_M0_TIMING_CLKDIV_BITS);
        timing |= (rxdelay << QMI_M0_TIMING_RXDELAY_LSB) |
                  (clkdiv << QMI_M0_TIMING_CLKDIV_LSB);
        qmi_hw->m[0].timing = timing;

        /* Ensure the new flash divisor is active before clk_sys changes. */
        (void)*(volatile uint32_t *)XIP_BASE;
        __compiler_memory_barrier();
}

void __no_inline_not_in_flash_func(psram_set_qmi_timing)(void)
{
        uint32_t sys_hz = clock_get_hz(clk_sys);
        uint32_t clkdiv = qmi_clkdiv_for_target(sys_hz, QMI_FLASH_TARGET_SCK_HZ);
        uint32_t rxdelay = clkdiv > 7u ? 7u : clkdiv;
        uint32_t timing = qmi_hw->m[0].timing;

        while ((ioqspi_hw->io[1].status & IO_QSPI_GPIO_QSPI_SS_STATUS_OUTTOPAD_BITS) !=
               IO_QSPI_GPIO_QSPI_SS_STATUS_OUTTOPAD_BITS) {
        }

        timing &= ~(QMI_M0_TIMING_RXDELAY_BITS | QMI_M0_TIMING_CLKDIV_BITS);
        timing |= (rxdelay << QMI_M0_TIMING_RXDELAY_LSB) |
                  (clkdiv << QMI_M0_TIMING_CLKDIV_LSB);
        qmi_hw->m[0].timing = timing;

        volatile uint32_t *ptr = (volatile uint32_t *)0x14000000;
        (void)*ptr;
}

static void psram_apply_m1_timing(uint32_t sys_hz, uint32_t clkdiv)
{
        clkdiv = psram_clamp_clkdiv(clkdiv);
        uint32_t psram_rxdelay = (clkdiv + 1u) > 7u ? 7u : (clkdiv + 1u);
#ifdef PICO_UMAC_PSRAM_TCEM_NS
        uint32_t psram_max_select = (uint32_t)(((uint64_t)PICO_UMAC_PSRAM_TCEM_NS * sys_hz) / (64ull * 1000000000ull));
        if (psram_max_select > 63u)
                psram_max_select = 63u;
#else
        uint32_t psram_max_select = qmi_scale_cycles_ceil(sys_hz, QMI_REF_SYS_HZ,
                                                          QMI_REF_PSRAM_MAXSEL,
                                                          63u);
#endif
        uint32_t psram_min_deselect = qmi_scale_cycles_ceil(sys_hz, QMI_REF_SYS_HZ,
                                                            QMI_REF_PSRAM_MINDESEL,
                                                            31u);

        qmi_hw->m[1].timing =
                (1 << QMI_M1_TIMING_COOLDOWN_LSB) |
                (QMI_M1_TIMING_PAGEBREAK_VALUE_1024 << QMI_M1_TIMING_PAGEBREAK_LSB) |
                (psram_max_select << QMI_M1_TIMING_MAX_SELECT_LSB) |
                (psram_min_deselect << QMI_M1_TIMING_MIN_DESELECT_LSB) |
                (psram_rxdelay << QMI_M1_TIMING_RXDELAY_LSB) |
                (clkdiv << QMI_M1_TIMING_CLKDIV_LSB);
        psram_clkdiv_value = clkdiv;
}

void psram_set_target_sck_hz(uint32_t target_hz)
{
        if (!target_hz)
                target_hz = QMI_TARGET_SCK_HZ;
        psram_target_sck_hz_value = target_hz;
        psram_apply_m1_timing(clock_get_hz(clk_sys),
                              qmi_clkdiv_for_target(clock_get_hz(clk_sys), target_hz));
}

void psram_set_sck_divider(uint32_t clkdiv)
{
        clkdiv = psram_clamp_clkdiv(clkdiv);
        psram_target_sck_hz_value = clock_get_hz(clk_sys) / clkdiv;
        psram_apply_m1_timing(clock_get_hz(clk_sys), clkdiv);
}

size_t __no_inline_not_in_flash_func(psram_detect)(void)
{
        int psram_size = 0;
        uint32_t intr_stash = save_and_disable_interrupts();

        qmi_hw->direct_csr = 30 << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS;

        while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
        }

        qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;

        qmi_hw->direct_tx = QMI_DIRECT_TX_OE_BITS |
                (QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB) |
                0xf5;

        while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
        }

        (void)qmi_hw->direct_rx;
        qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS);

        qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
        uint8_t mfid = 0;
        uint8_t kgd = 0;
        uint8_t eid = 0;

        for (size_t i = 0; i < 7; i++) {
                qmi_hw->direct_tx = (i == 0) ? 0x9f : 0xff;

                while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_TXEMPTY_BITS) == 0) {
                }

                while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
                }

                if (i == 4) {
                        mfid = qmi_hw->direct_rx;
                } else if (i == 5) {
                        kgd = qmi_hw->direct_rx;
                } else if (i == 6) {
                        eid = qmi_hw->direct_rx;
                } else {
                        (void)qmi_hw->direct_rx;
                }
        }

        qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS | QMI_DIRECT_CSR_EN_BITS);

#ifdef PICO_UMAC_PSRAM_ISSI_BYTES
        /* ISSI SerialRAM (MF ID 9Dh, KGD 5Dh pass): the datasheet does not document a density field in the EID,
         * so the size comes from the board header (IS66WVS16M8FBLL: 16 MB, two stacked 64 Mb dies). */
        if (kgd == 0x5d && mfid == 0x9d) {
                psram_size = PICO_UMAC_PSRAM_ISSI_BYTES;
        } else
#else
        (void)mfid;
#endif
        if (kgd == 0x5d) {
                psram_size = 1024 * 1024;
                uint8_t size_id = eid >> 5;
                if (eid == 0x26 || size_id == 2) {
                        psram_size *= 8;
                } else if (size_id == 0) {
                        psram_size *= 2;
                } else if (size_id == 1) {
                        psram_size *= 4;
                }
        }

        restore_interrupts(intr_stash);
        return psram_size;
}

size_t __no_inline_not_in_flash_func(psram_init)(uint cs_pin)
{
        uint32_t sys_hz = clock_get_hz(clk_sys);
        uint32_t direct_clkdiv = qmi_clkdiv_for_target(sys_hz, QMI_DIRECT_TARGET_HZ);
        uint32_t psram_clkdiv = qmi_clkdiv_for_target(sys_hz, psram_target_sck_hz_value);

        gpio_set_function(cs_pin, GPIO_FUNC_XIP_CS1);

        size_t psram_size = psram_detect();
        if (!psram_size) {
                return 0;
        }

        /* Match the SparkFun / industry-reference APS6404L setup pattern:
         * after detect, re-enable direct mode and send 0x66 (RSTEN), 0x99
         * (RST), 0x35 (QUAD ENABLE) as three back-to-back CS toggles with
         * 20 NOPs between each CS deassertion. SYSRESETREQ / cold_reset
         * resets the MCU but NOT the external PSRAM die — without this
         * explicit chip-level reset the APS6404L can survive a reflash in
         * whatever mode the prior firmware left it in, and only a full
         * power cycle recovers. See SparkFun sfe_psram.c setup_psram().
         *
         * CRITICAL: the command bytes MUST be inlined as immediate
         * constants, NOT read from a `static const` array. While QMI is
         * in direct mode, flash XIP is blocked — any ldr from .rodata
         * (which lives in flash) BusFaults. Using three literal writes
         * with inline asm-friendly constants keeps the entire loop
         * operating from RAM + registers only. */
        uint32_t intr_stash = save_and_disable_interrupts();

        qmi_hw->direct_csr = 30 << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS;
        while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
        }

        for (uint8_t i = 0; i < 3; i++) {
                uint32_t cmd;
                switch (i) {
                case 0: cmd = 0x66u; break;   /* RSTEN */
                case 1: cmd = 0x99u; break;   /* RST */
                default: cmd = 0x35u; break;  /* QUAD ENABLE */
                }
                qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
                qmi_hw->direct_tx = cmd;
                while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
                }
                qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS);
                for (size_t j = 0; j < 20; j++)
                        __asm__ volatile ("nop");
                (void)qmi_hw->direct_rx;
        }

        qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS | QMI_DIRECT_CSR_EN_BITS);

        restore_interrupts(intr_stash);

        psram_set_qmi_timing();

        psram_apply_m1_timing(sys_hz, psram_clkdiv);

        qmi_hw->m[1].rfmt =
                (QMI_M0_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_PREFIX_WIDTH_LSB) |
                (QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB) |
                (QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB) |
                (QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB) |
                (QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB) |
                (QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB) |
                (6 << QMI_M0_RFMT_DUMMY_LEN_LSB);
        qmi_hw->m[1].rcmd = 0xeb;

        qmi_hw->m[1].wfmt =
                (QMI_M0_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_PREFIX_WIDTH_LSB) |
                (QMI_M0_WFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_WFMT_ADDR_WIDTH_LSB) |
                (QMI_M0_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_SUFFIX_WIDTH_LSB) |
                (QMI_M0_WFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_WFMT_DUMMY_WIDTH_LSB) |
                (QMI_M0_WFMT_DATA_WIDTH_VALUE_Q << QMI_M0_WFMT_DATA_WIDTH_LSB) |
                (QMI_M0_WFMT_PREFIX_LEN_VALUE_8 << QMI_M0_WFMT_PREFIX_LEN_LSB);
        qmi_hw->m[1].wcmd = 0x38;

        qmi_hw->direct_csr = 0;
        hw_set_bits(&xip_ctrl_hw->ctrl, XIP_CTRL_WRITABLE_M1_BITS);

        return psram_size;
}
