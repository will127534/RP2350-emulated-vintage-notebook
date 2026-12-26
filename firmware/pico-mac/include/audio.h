#ifndef AUDIO_H
#define AUDIO_H

#include <inttypes.h>
#include <stdbool.h>

#if USE_I2S_AUDIO
void audio_init(void);
void audio_task(void);
void audio_vsync(uint32_t frame_us);
bool audio_alert_start(uint16_t alert_id);
uint8_t audio_debug_stage_get(void);
uint8_t audio_debug_i2c_op_get(void);
uint8_t audio_debug_i2c_page_get(void);
uint8_t audio_debug_i2c_reg_get(void);
int16_t audio_debug_i2c_rc_get(void);
uint32_t audio_debug_pcm_sig_get(void);
uint32_t audio_debug_pcm_abs_get(void);
int16_t audio_debug_pcm_min_get(void);
int16_t audio_debug_pcm_max_get(void);
uint32_t audio_debug_dma_sig_get(void);
uint32_t audio_debug_dma_abs_get(void);
int16_t audio_debug_dma_min_get(void);
int16_t audio_debug_dma_max_get(void);
uint32_t audio_debug_dma_nonzero_get(void);
uint32_t audio_debug_underruns_get(void);
uint32_t audio_debug_dropped_get(void);
uint32_t audio_debug_ring_level_get(void);
uint32_t audio_debug_irq_count_get(void);
uint32_t audio_debug_mclk_hz_get(void);
uint32_t audio_debug_i2s_target_millihz_get(void);
uint32_t audio_debug_i2s_actual_millihz_get(void);
uint32_t audio_debug_i2s_clkdiv_fixed8_get(void);
void audio_debug_set_test_tone(bool on);
#else
static inline void audio_init(void) {}
static inline void audio_task(void) {}
static inline void audio_vsync(uint32_t frame_us) { (void)frame_us; }
static inline bool audio_alert_start(uint16_t alert_id) { (void)alert_id; return false; }
static inline uint8_t audio_debug_stage_get(void) { return 0; }
static inline uint8_t audio_debug_i2c_op_get(void) { return 0; }
static inline uint8_t audio_debug_i2c_page_get(void) { return 0; }
static inline uint8_t audio_debug_i2c_reg_get(void) { return 0; }
static inline int16_t audio_debug_i2c_rc_get(void) { return 0; }
static inline uint32_t audio_debug_pcm_sig_get(void) { return 0; }
static inline uint32_t audio_debug_pcm_abs_get(void) { return 0; }
static inline int16_t audio_debug_pcm_min_get(void) { return 0; }
static inline int16_t audio_debug_pcm_max_get(void) { return 0; }
static inline uint32_t audio_debug_dma_sig_get(void) { return 0; }
static inline uint32_t audio_debug_dma_abs_get(void) { return 0; }
static inline int16_t audio_debug_dma_min_get(void) { return 0; }
static inline int16_t audio_debug_dma_max_get(void) { return 0; }
static inline uint32_t audio_debug_dma_nonzero_get(void) { return 0; }
static inline uint32_t audio_debug_underruns_get(void) { return 0; }
static inline uint32_t audio_debug_dropped_get(void) { return 0; }
static inline uint32_t audio_debug_ring_level_get(void) { return 0; }
static inline uint32_t audio_debug_irq_count_get(void) { return 0; }
static inline uint32_t audio_debug_mclk_hz_get(void) { return 0; }
static inline uint32_t audio_debug_i2s_target_millihz_get(void) { return 0; }
static inline uint32_t audio_debug_i2s_actual_millihz_get(void) { return 0; }
static inline uint32_t audio_debug_i2s_clkdiv_fixed8_get(void) { return 0; }
static inline void audio_debug_set_test_tone(bool on) { (void)on; }
#endif

#endif
