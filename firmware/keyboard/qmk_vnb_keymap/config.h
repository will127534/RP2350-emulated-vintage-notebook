#pragma once
/* PA15 = TIM2_CH1, AF2. 48 MHz / 6 = 8 MHz counter, 320 ticks = 25 kHz: the AP3032 datasheet asks for PWM dimming at 25 kHz. */
#define BACKLIGHT_PWM_DRIVER            PWMD2
#define BACKLIGHT_PWM_CHANNEL           1
#define BACKLIGHT_PAL_MODE              2
#define BACKLIGHT_PWM_COUNTER_FREQUENCY 8000000
#define BACKLIGHT_PWM_PERIOD            320

/* Keep scanning and reporting when USB is suspended or absent: the keys also go out over I2C (keymap.c), which is the only
 * way they reach the notebook while its USB port works as a device. */
#define NO_USB_STARTUP_CHECK
