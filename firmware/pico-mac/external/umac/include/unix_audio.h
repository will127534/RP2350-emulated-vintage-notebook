#ifndef UNIX_AUDIO_H
#define UNIX_AUDIO_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum unix_audio_lane_mode {
        UNIX_AUDIO_LANE_AUTO = 0,
        UNIX_AUDIO_LANE_FIXED0,
        UNIX_AUDIO_LANE_FIXED1,
};

struct unix_audio_config {
        const char *wav_path;
        enum unix_audio_lane_mode lane_mode;
        unsigned int heartbeat_vsyncs;
};

struct unix_audio_ctx {
        FILE *wav;
        enum unix_audio_lane_mode lane_mode;
        unsigned int heartbeat_vsyncs;
        uint32_t wav_samples;
        uint32_t last_t1_services;
        uint32_t prev_sig;
        uint32_t prev_even_sig;
        uint32_t prev_odd_sig;
        uint32_t silence_vbls;
        uint32_t stale_vbls;
        uint32_t timer_vbls;
        uint32_t pb7_cycle_remainder;
        uint32_t pb7_cycles_until_edge;
        uint16_t pb7_last_latch;
        unsigned int prev_base;
        int prev_page2;
        int prev_lane;
        int pb7_last_mode;
        int pb7_level;
        int running;
        unsigned int trace_frames_remaining;
        unsigned int hb_count;
};

extern volatile uint32_t guest_last_syserror_code;
extern volatile uint32_t guest_last_syserror_pc;
extern volatile uint32_t guest_syserror_count;
extern volatile uint32_t guest_dbg_count;
extern volatile uint32_t guest_dbg_last_d0;
extern volatile uint32_t guest_dbg_last_a0;
extern volatile uint32_t guest_dbg_last_pc;

void unix_audio_init(struct unix_audio_ctx *ctx, const struct unix_audio_config *cfg);
void unix_audio_close(struct unix_audio_ctx *ctx);
void unix_audio_vsync(struct unix_audio_ctx *ctx, uint64_t wall_usec);
bool unix_audio_alert_start(uint16_t alert_id);

#endif
