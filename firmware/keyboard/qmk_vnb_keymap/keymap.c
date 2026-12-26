// Copyright 2025 Solder Party
// Changed 2026 for the vintage notebook by Will Whang: key light by report and I2C, I2C keyboard, boot loader jump
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H

enum CUSTOM_KEYCODES {
  KC_SPC2 = SAFE_RANGE,
  KC_SPC3,
};

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [0] = LAYOUT(
        KC_ESC,  KC_F1,   _______, KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_BSPC, KC_MINS, KC_LBRC, KC_ENT,
        KC_GRV,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,    KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_EQL,
        KC_E,    KC_Q,    KC_W,    KC_TAB,  KC_R,    KC_T,    KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_RBRC,
        MO(1),   KC_A,    KC_S,    KC_D,    KC_F,    KC_G,    KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,
        KC_LSFT, KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,    KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH, KC_UP,
        KC_LCTL, KC_LGUI, KC_LALT, KC_BSLS, KC_SPC,  KC_SPC2, KC_SPC3, KC_RALT, KC_LEFT, KC_DOWN, KC_RGHT, KC_RSFT
    ),
    [1] = LAYOUT(
        _______, _______, _______, _______, _______, _______, _______, _______, KC_DEL,  KC_F11,  _______, _______,
        _______, KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F12,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, KC_PGUP,
        _______, _______, _______, _______, BL_STEP, BL_STEP, BL_STEP, _______, KC_HOME, KC_PGDN, KC_END,  _______
    ),
};

// Prevent sending multiple space presses if more than one space dome is pressed at the same time
bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    static uint8_t space_press_count = 0;

    switch (keycode) {
        case KC_SPC:
        case KC_SPC2:
        case KC_SPC3:
            if (record->event.pressed) {
                if (space_press_count == 0)
                    register_code(KC_SPC);

                space_press_count++;
            } else {
                space_press_count--;

                if (space_press_count == 0)
                  unregister_code(KC_SPC);
            }
            return false;
    }

    return true;
}

/* The notebook (RP2350) sets the backlight through the keyboard LED report: bits 4..7 = level + 1 (1..9 = level 0..8).
 * 0 = no request (what any ordinary computer sends). 0xF0 exactly = restart into the ST bootloader, so the keyboard can be
 * reflashed over SWD from the debug port without anyone holding a key at power-on. */
static void vnb_command(uint8_t raw) {
    uint8_t v = raw >> 4;

    if (raw == 0xF0) {
        reset_keyboard();
    } else if (v >= 1 && v <= BACKLIGHT_LEVELS + 1 && get_backlight_level() != v - 1) {
        backlight_level(v - 1);
    }
}

bool led_update_user(led_t led_state) {
    vnb_command(led_state.raw);
    return true;
}

/* ---- The same keys over I2C -----------------------------------------------------------------------------------------------
 * The notebook's RP2350 has one USB port. When it acts as a USB device on port A, the hub this keyboard hangs on is off the
 * bus, so the keys also go out on the board's I2C0 (PB6 SCL / PB7 SDA, I2C1 AF1; shared with the trackpad 0x74, the codec
 * 0x18 and the RTC 0x52). This chip is a slave at 0x42:
 *   read, up to 10 bytes:  count, ~count, modifiers, six key codes (USB HID usage codes, as in the boot report), check
 *                          count goes up by one each time the report changes; check = XOR of the nine bytes before it ^ 0x5A
 *   write, one byte:       the same value as the keyboard LED report above (backlight level, 0xF0 = bootloader)
 * No clock stretching (NOSTRETCH): this chip can then never hold SCL down, whatever this firmware does, so it cannot take
 * the trackpad and the codec with it. The price: a byte the interrupt did not supply in time goes out as 0xFF, which the
 * two check fields catch. What a read sends was copied when the transfer before it ended (RM0091 26.4.8: with NOSTRETCH the
 * first byte must already be in TXDR when the address comes).
 * QMK's own USB suspend loop is off (NO_USB_STARTUP_CHECK in config.h): with the hub off the keyboard would sit in it. */
#include <string.h>

#define VNB_I2C_ADDR   0x42
#define VNB_REPORT_LEN 10

static volatile uint8_t vnb_latest[VNB_REPORT_LEN]; /* written by the main loop with interrupts off */
static uint8_t          vnb_tx[VNB_REPORT_LEN];     /* what the transfer under way sends */
static volatile uint8_t vnb_tx_i, vnb_cmd, vnb_cmd_new;

OSAL_IRQ_HANDLER(STM32_I2C1_GLOBAL_HANDLER) {
    OSAL_IRQ_PROLOGUE();
    uint32_t isr = I2C1->ISR;

    if (isr & I2C_ISR_ADDR) {
        vnb_tx_i  = 1; /* byte 0 is in TXDR already */
        I2C1->ICR = I2C_ICR_ADDRCF;
    }
    if (isr & I2C_ISR_RXNE) {
        vnb_cmd     = (uint8_t)I2C1->RXDR;
        vnb_cmd_new = 1;
    }
    if (isr & I2C_ISR_TXIS) {
        I2C1->TXDR = vnb_tx_i < VNB_REPORT_LEN ? vnb_tx[vnb_tx_i] : 0xFF;
        if (vnb_tx_i < 255) vnb_tx_i++;
    }
    if (isr & I2C_ISR_NACKF) {
        I2C1->ICR = I2C_ICR_NACKCF;
    }
    if (isr & I2C_ISR_STOPF) {
        for (uint8_t i = 0; i < VNB_REPORT_LEN; i++)
            vnb_tx[i] = vnb_latest[i];
        I2C1->ISR  = I2C_ISR_TXE; /* empty TXDR */
        I2C1->TXDR = vnb_tx[0];
        I2C1->ICR  = I2C_ICR_STOPCF;
    }
    if (isr & (I2C_ISR_BERR | I2C_ISR_ARLO | I2C_ISR_OVR)) {
        I2C1->ICR = I2C_ICR_BERRCF | I2C_ICR_ARLOCF | I2C_ICR_OVRCF;
    }
    OSAL_IRQ_EPILOGUE();
}

static void vnb_report_put(uint8_t count) {
    uint8_t r[VNB_REPORT_LEN], x = 0x5A;

    r[0] = count;
    r[1] = (uint8_t)~count;
    r[2] = keyboard_report->mods;
    memcpy(r + 3, keyboard_report->keys, 6);
    for (uint8_t i = 0; i < VNB_REPORT_LEN - 1; i++)
        x ^= r[i];
    r[VNB_REPORT_LEN - 1] = x;
    chSysLock();
    for (uint8_t i = 0; i < VNB_REPORT_LEN; i++)
        vnb_latest[i] = r[i];
    chSysUnlock();
}

void keyboard_post_init_user(void) {
    vnb_report_put(0);
    memcpy(vnb_tx, (const uint8_t *)vnb_latest, VNB_REPORT_LEN);

    RCC->CFGR3 |= RCC_CFGR3_I2C1SW; /* I2C1 clocked from SYSCLK (48 MHz): the HSI is not kept running for it */
    rccEnableI2C1(true);
    palSetPadMode(GPIOB, 6, PAL_MODE_ALTERNATE(1) | PAL_STM32_OTYPE_OPENDRAIN);
    palSetPadMode(GPIOB, 7, PAL_MODE_ALTERNATE(1) | PAL_STM32_OTYPE_OPENDRAIN);
    I2C1->CR1     = 0;
    I2C1->TIMINGR = 0xB0420F13; /* RM0091 table "examples of timing settings", 100 kHz at 48 MHz */
    I2C1->OAR1    = I2C_OAR1_OA1EN | (VNB_I2C_ADDR << 1);
    I2C1->CR1     = I2C_CR1_NOSTRETCH | I2C_CR1_ADDRIE | I2C_CR1_TXIE | I2C_CR1_RXIE | I2C_CR1_STOPIE | I2C_CR1_NACKIE | I2C_CR1_ERRIE;
    I2C1->CR1    |= I2C_CR1_PE;
    I2C1->TXDR    = vnb_tx[0];
    nvicEnableVector(STM32_I2C1_GLOBAL_NUMBER, 2);
}

void housekeeping_task_user(void) {
    static uint8_t count, last[7];
    uint8_t        now[7];

    now[0] = keyboard_report->mods;
    memcpy(now + 1, keyboard_report->keys, 6);
    if (memcmp(now, last, sizeof now)) {
        memcpy(last, now, sizeof now);
        vnb_report_put(++count);
    }
    if (vnb_cmd_new) {
        chSysLock();
        uint8_t c   = vnb_cmd;
        vnb_cmd_new = 0;
        chSysUnlock();
        vnb_command(c);
    }
}

/* QMK jumps into ST's ROM bootloader from early init without mapping system memory at address 0. This chip is a Cortex-M0 (no
 * VTOR), so the bootloader then took its interrupts from QMK's vector table, never finished USB enumeration and had SWD switched
 * off (2026-12-20). Here: right after the reset, map system memory at 0 first, then jump. */
extern bool bootloader_marker_active(void);
extern void bootloader_marker_disable(void);

void early_hardware_init_pre(void) {
    if (!bootloader_marker_active()) return;
    bootloader_marker_disable();
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->CFGR1 = (SYSCFG->CFGR1 & ~SYSCFG_CFGR1_MEM_MODE) | SYSCFG_CFGR1_MEM_MODE_0;
    const uint32_t *rom = (const uint32_t *)STM32_BOOTLOADER_ADDRESS;
    __set_MSP(rom[0]);
    ((void (*)(void))rom[1])();
    while (1) {
    }
}
