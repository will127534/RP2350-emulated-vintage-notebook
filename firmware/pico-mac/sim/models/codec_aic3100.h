/*
 * TI TLV320AIC3100 codec model for the virtual notebook board (see codec_aic3100.c).
 * codec_aic3100_init() / codec_aic3100_finish() are declared in ../hal/sim.h.
 */
#ifndef CODEC_AIC3100_H
#define CODEC_AIC3100_H

#ifdef __cplusplus
extern "C" {
#endif

/* Plug event on the headset jack. inserted: 0 = plug removed, 1 = stereo headphones (no microphone),
 * 2 = headset with microphone. The event is only seen by the codec if headset detection is enabled
 * (page 0 / register 67, D7); after the programmed debounce it sets the sticky flag (page 0 / reg 44 D4),
 * the status flag (reg 46 D4), the type (reg 67 D6-D5) and raises INT1 / INT2 if enabled (reg 48 / 49 D7),
 * which reach GPIO1 or DOUT if those pins are programmed as INT outputs (reg 51 / reg 53).
 * Safe to call from any thread. */
void codec_aic3100_inject_headset(int inserted);

/* Overcurrent on the class-D output (SPKP / SPKM). on: 1 = fault present, 0 = removed. While present and the
 * speaker stage is powered, the stage latches off: page 1 / register 32 D0 reads 1 and the sticky flag page 0 /
 * register 44 D7 is set. A speaker power-stage reset (register 32 D7 0 -> 1) clears it only if the fault is gone;
 * more than three resets into a standing fault is reported (SLAS667C 7.3.10.12.2). Safe to call from any thread. */
void codec_aic3100_inject_speaker_short(int on);

/* Analog voltage (mV) on the VOL/MICDET pin, used only when the DAC volume is under pin control
 * (page 0 / register 116, D7 = 1). The default (-1) derives it from the board: the pin is on the headset
 * microphone net, fed from MICBIAS through a resistor, so it follows the programmed MICBIAS voltage
 * (0 V while MICBIAS is powered down). Safe to call from any thread. */
void codec_aic3100_set_volpin_mv(int mv);

#ifdef __cplusplus
}
#endif
#endif
