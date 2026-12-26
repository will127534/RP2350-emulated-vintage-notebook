#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alert_compat_data.h"
#include "machw.h"
#include "umac.h"
#include "via.h"
#include "unix_audio.h"

#define AUDIO_SAMPLE_RATE_HZ             22256u
#define AUDIO_VIA_TIMER_CLOCK_HZ         783360u
#define MAC_SOUND_FRAME_SAMPLES          370u
#define MAC_SOUND_INTERLEAVE_BYTES       2u
#define AUDIO_GUEST_ACTIVE_NONMID_MIN    16u
#define AUDIO_GUEST_ACTIVE_ABSDEV_MIN    512u
#define AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN 8u
#define AUDIO_GUEST_SILENCE_STOP_VBLS    4u
#define AUDIO_GUEST_STALE_STOP_VBLS      8u
#define AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS 4u

volatile uint32_t guest_last_syserror_code;
volatile uint32_t guest_last_syserror_pc;
volatile uint32_t guest_syserror_count;
volatile uint32_t guest_last_exception_vector;
volatile uint32_t guest_last_exception_pc;
volatile uint32_t guest_last_exception_opcode;
volatile uint32_t guest_last_exception_sr;
volatile uint32_t guest_last_exception_sp;
volatile uint32_t guest_exception_count;
volatile uint32_t guest_fatal_latched;
volatile uint32_t guest_fatal_vector;
volatile uint32_t guest_fatal_pc;
volatile uint32_t guest_fatal_opcode;
volatile uint32_t guest_fatal_sr;
volatile uint32_t guest_fatal_sp;
volatile uint32_t guest_fatal_trace_index;
volatile uint32_t guest_fatal_dar[16];
volatile uint32_t guest_fatal_trace_pc[32];
volatile uint16_t guest_fatal_trace_opcode[32];
volatile uint32_t guest_dbg_count;
volatile uint32_t guest_dbg_last_d0;
volatile uint32_t guest_dbg_last_a0;
volatile uint32_t guest_dbg_last_pc;

static const uint32_t mac_volume_mult[] = {
        8192u, 9362u, 10922u, 13107u, 16384u, 21845u, 32768u
};

static const uint8_t mac_volume_offset[] = {
        112u, 110u, 107u, 103u, 96u, 86u, 64u, 0u
};

static struct unix_audio_ctx *unix_audio_active_ctx;
static const struct alert_compat_sound *unix_audio_alert_sound;
static uint32_t unix_audio_alert_pos;

struct unix_audio_buf_stats {
        unsigned int base;
        int lane;
        bool active;
        uint32_t signature;
        uint32_t even_sig;
        uint32_t odd_sig;
        uint32_t non_mid;
        uint32_t absdev;
        uint32_t transitions;
        uint8_t min_sample;
        uint8_t max_sample;
        bool flat;
};

static void wav_write_header(FILE *wav, uint32_t sample_count)
{
        uint32_t data_bytes = sample_count * sizeof(int16_t);
        uint32_t riff_bytes = 36u + data_bytes;
        uint16_t audio_format = 1u;
        uint16_t num_channels = 1u;
        uint16_t block_align = num_channels * sizeof(int16_t);
        uint32_t byte_rate = AUDIO_SAMPLE_RATE_HZ * block_align;
        uint16_t bits_per_sample = 16u;

        rewind(wav);
        fwrite("RIFF", 1, 4, wav);
        fwrite(&riff_bytes, 4, 1, wav);
        fwrite("WAVE", 1, 4, wav);
        fwrite("fmt ", 1, 4, wav);
        {
                uint32_t fmt_size = 16u;
                fwrite(&fmt_size, 4, 1, wav);
        }
        fwrite(&audio_format, 2, 1, wav);
        fwrite(&num_channels, 2, 1, wav);
        fwrite(&(uint32_t){ AUDIO_SAMPLE_RATE_HZ }, 4, 1, wav);
        fwrite(&byte_rate, 4, 1, wav);
        fwrite(&block_align, 2, 1, wav);
        fwrite(&bits_per_sample, 2, 1, wav);
        fwrite("data", 1, 4, wav);
        fwrite(&data_bytes, 4, 1, wav);
}

static unsigned int unix_audio_sound_buffer_offset(uint8_t *ram)
{
        uint32_t sb = ((uint32_t)ram[0x266] << 24) |
                      ((uint32_t)ram[0x267] << 16) |
                      ((uint32_t)ram[0x268] << 8) |
                      ((uint32_t)ram[0x269]);
        unsigned int max_offset = RAM_SIZE -
                                  (MAC_SOUND_FRAME_SAMPLES * MAC_SOUND_INTERLEAVE_BYTES);
        unsigned int main_off = umac_get_sound_buffer_offset(0);
        unsigned int alt_off = umac_get_sound_buffer_offset(1);

        sb &= 0x00ffffffu;
        if ((sb == main_off || sb == alt_off) && sb <= max_offset)
                return sb;
        if (sb >= (RAM_SIZE - 0x10000u) && sb <= max_offset)
                return sb;
        return main_off;
}

static int16_t mac_u8_to_pcm(uint8_t sample)
{
        int32_t pcm = ((int32_t)sample - 128) << 8;

        if (pcm > 32767)
                pcm = 32767;
        if (pcm < -32768)
                pcm = -32768;
        return (int16_t)pcm;
}

static uint8_t mac_apply_volume_u8(uint8_t sample, uint8_t volume)
{
        if (volume >= 7u)
                return sample;

        return (uint8_t)(((uint32_t)sample * mac_volume_mult[volume] >> 16) +
                         mac_volume_offset[volume]);
}

static void unix_audio_render_compat_frame(int16_t pcm[MAC_SOUND_FRAME_SAMPLES],
                                           uint8_t volume)
{
        for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                uint8_t raw = 0x80u;

                if (unix_audio_alert_sound &&
                    unix_audio_alert_pos < unix_audio_alert_sound->sample_count) {
                        raw = unix_audio_alert_sound->samples[unix_audio_alert_pos++];
                }

                raw = mac_apply_volume_u8(raw, volume);
                pcm[i] = mac_u8_to_pcm(raw);
        }

        if (unix_audio_alert_sound &&
            unix_audio_alert_pos >= unix_audio_alert_sound->sample_count) {
                unix_audio_alert_sound = NULL;
                unix_audio_alert_pos = 0;
        }
}

static uint32_t unix_audio_t1_half_period_cycles(uint16_t t1_latch)
{
        uint32_t cycles = (uint32_t)t1_latch + 2u;

        return cycles ? cycles : 1u;
}

static void unix_audio_pb7_sync(struct unix_audio_ctx *ctx, bool timer_active,
                                int pb7_square_wave, int pb7_level,
                                uint16_t t1_latch)
{
        int mode = 0;

        if (timer_active)
                mode = pb7_square_wave ? 2 : 1;

        if (mode != ctx->pb7_last_mode || t1_latch != ctx->pb7_last_latch) {
                ctx->pb7_last_mode = mode;
                ctx->pb7_last_latch = t1_latch;
                ctx->pb7_level = pb7_level ? 1 : 0;
                ctx->pb7_cycles_until_edge =
                        unix_audio_t1_half_period_cycles(t1_latch);
                ctx->pb7_cycle_remainder = 0;
        }
}

static uint8_t unix_audio_pb7_modulate_u8(struct unix_audio_ctx *ctx, uint8_t sample,
                                          bool timer_active, int pb7_square_wave,
                                          uint16_t t1_latch)
{
        uint64_t total;
        uint32_t cycles;
        uint32_t high_cycles = 0;
        uint32_t remaining;

        if (!timer_active)
                return sample;

        total = (uint64_t)ctx->pb7_cycle_remainder + AUDIO_VIA_TIMER_CLOCK_HZ;
        cycles = (uint32_t)(total / AUDIO_SAMPLE_RATE_HZ);
        ctx->pb7_cycle_remainder = (uint32_t)(total % AUDIO_SAMPLE_RATE_HZ);

        if (!cycles)
                return ctx->pb7_level ? sample : 0u;

        remaining = cycles;
        while (remaining) {
            uint32_t run;

            if (!ctx->pb7_cycles_until_edge) {
                    if (ctx->pb7_level)
                            high_cycles += remaining;
                    break;
            }

            run = ctx->pb7_cycles_until_edge;
            if (run > remaining)
                    run = remaining;

            if (ctx->pb7_level)
                    high_cycles += run;

            remaining -= run;
            ctx->pb7_cycles_until_edge -= run;

            if (!ctx->pb7_cycles_until_edge) {
                    if (pb7_square_wave) {
                            ctx->pb7_level ^= 1;
                            ctx->pb7_cycles_until_edge =
                                    unix_audio_t1_half_period_cycles(t1_latch);
                    } else {
                            ctx->pb7_level = 1;
                            ctx->pb7_cycles_until_edge = 0;
                    }
            }
        }

        return (uint8_t)(((uint32_t)sample * high_cycles + (cycles / 2u)) / cycles);
}

static int unix_audio_pick_lane(struct unix_audio_ctx *ctx, const bool active[2],
                                const bool sig_changed[2],
                                const uint32_t absdev[2],
                                const uint32_t non_mid[2],
                                const uint32_t transitions[2],
                                const bool flat[2],
                                int prev_lane_hint)
{
        int lane = 0;

        switch (ctx->lane_mode) {
        case UNIX_AUDIO_LANE_FIXED1:
                return 1;
        case UNIX_AUDIO_LANE_FIXED0:
                return 0;
        case UNIX_AUDIO_LANE_AUTO:
        default:
                if (active[0] != active[1]) {
                        lane = active[1] ? 1 : 0;
                } else if (active[0] && active[1] && flat[0] != flat[1]) {
                        lane = flat[0] ? 1 : 0;
                } else if (active[0] && active[1] && sig_changed[0] != sig_changed[1]) {
                        lane = sig_changed[1] ? 1 : 0;
                } else if (active[0] && active[1]) {
                        lane = (transitions[1] > transitions[0]) ? 1 : 0;
                        if (transitions[0] == transitions[1]) {
                                lane = (absdev[1] > absdev[0]) ? 1 : 0;
                                if (absdev[0] == absdev[1])
                                        lane = (non_mid[1] > non_mid[0]) ? 1 : 0;
                        }
                        if (prev_lane_hint >= 0) {
                                uint32_t prev_tr = transitions[prev_lane_hint];
                                uint32_t other_tr = transitions[prev_lane_hint ^ 1];
                                uint32_t prev_abs = absdev[prev_lane_hint];
                                uint32_t other_abs = absdev[prev_lane_hint ^ 1];

                                if (prev_tr + 4u >= other_tr &&
                                    prev_abs + 128u >= other_abs)
                                        lane = prev_lane_hint;
                        }
                } else if (prev_lane_hint >= 0) {
                        lane = prev_lane_hint;
                }
                return lane;
        }
}

static void unix_audio_analyze_base(struct unix_audio_ctx *ctx, uint8_t *ram,
                                    unsigned int base, int prev_lane_hint,
                                    struct unix_audio_buf_stats *out)
{
        uint32_t sig[2] = { 2166136261u, 2166136261u };
        uint32_t absdev[2] = { 0, 0 };
        uint32_t non_mid[2] = { 0, 0 };
        uint32_t transitions[2] = { 0, 0 };
        bool sig_changed[2];
        bool flat[2];
        uint8_t min_sample[2] = { 0xffu, 0xffu };
        uint8_t max_sample[2] = { 0x00u, 0x00u };
        uint8_t prev_sample[2] = { 0x80u, 0x80u };
        bool active[2];
        int lane;

        for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                uint8_t even = ram[base + (i * MAC_SOUND_INTERLEAVE_BYTES)];
                uint8_t odd = ram[base + (i * MAC_SOUND_INTERLEAVE_BYTES) + 1u];

                sig[0] ^= even;
                sig[0] *= 16777619u;
                sig[1] ^= odd;
                sig[1] *= 16777619u;

                absdev[0] += even > 0x80u ? even - 0x80u : 0x80u - even;
                absdev[1] += odd > 0x80u ? odd - 0x80u : 0x80u - odd;
                if (even != 0x80u)
                        non_mid[0]++;
                if (odd != 0x80u)
                        non_mid[1]++;
                if (i) {
                        if (even != prev_sample[0])
                                transitions[0]++;
                        if (odd != prev_sample[1])
                                transitions[1]++;
                }
                if (even < min_sample[0])
                        min_sample[0] = even;
                if (even > max_sample[0])
                        max_sample[0] = even;
                if (odd < min_sample[1])
                        min_sample[1] = odd;
                if (odd > max_sample[1])
                        max_sample[1] = odd;
                prev_sample[0] = even;
                prev_sample[1] = odd;
        }

        flat[0] = transitions[0] < AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN &&
                  (uint32_t)(max_sample[0] - min_sample[0]) <= 1u;
        flat[1] = transitions[1] < AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN &&
                  (uint32_t)(max_sample[1] - min_sample[1]) <= 1u;
        active[0] = non_mid[0] >= AUDIO_GUEST_ACTIVE_NONMID_MIN &&
                    absdev[0] >= AUDIO_GUEST_ACTIVE_ABSDEV_MIN &&
                    !flat[0];
        active[1] = non_mid[1] >= AUDIO_GUEST_ACTIVE_NONMID_MIN &&
                    absdev[1] >= AUDIO_GUEST_ACTIVE_ABSDEV_MIN &&
                    !flat[1];
        sig_changed[0] = sig[0] != ctx->prev_even_sig;
        sig_changed[1] = sig[1] != ctx->prev_odd_sig;
        lane = unix_audio_pick_lane(ctx, active, sig_changed, absdev, non_mid, transitions,
                                    flat,
                                    prev_lane_hint);
        ctx->prev_even_sig = sig[0];
        ctx->prev_odd_sig = sig[1];

        memset(out, 0, sizeof(*out));
        out->base = base;
        out->lane = lane;
        out->active = active[lane];
        out->signature = sig[lane];
        out->even_sig = sig[0];
        out->odd_sig = sig[1];
        out->non_mid = non_mid[lane];
        out->absdev = absdev[lane];
        out->transitions = transitions[lane];
        out->min_sample = min_sample[lane];
        out->max_sample = max_sample[lane];
        out->flat = flat[lane];
}

void unix_audio_init(struct unix_audio_ctx *ctx, const struct unix_audio_config *cfg)
{
        memset(ctx, 0, sizeof(*ctx));
        ctx->lane_mode = cfg ? cfg->lane_mode : UNIX_AUDIO_LANE_AUTO;
        ctx->heartbeat_vsyncs = (cfg && cfg->heartbeat_vsyncs) ? cfg->heartbeat_vsyncs : 60u;
        ctx->prev_page2 = -1;
        ctx->prev_lane = -1;
        ctx->prev_base = umac_get_sound_buffer_offset(0);
        ctx->prev_even_sig = 2166136261u;
        ctx->prev_odd_sig = 2166136261u;
        ctx->pb7_last_mode = -1;
        ctx->pb7_level = 1;
        ctx->pb7_last_latch = 0xffffu;
        unix_audio_active_ctx = ctx;
        unix_audio_alert_sound = NULL;
        unix_audio_alert_pos = 0;

        if (cfg && cfg->wav_path) {
                ctx->wav = fopen(cfg->wav_path, "wb+");
                if (!ctx->wav) {
                        perror("wav");
                } else {
                        uint8_t blank[44] = {0};
                        fwrite(blank, 1, sizeof(blank), ctx->wav);
                }
        }
}

void unix_audio_close(struct unix_audio_ctx *ctx)
{
        if (ctx == unix_audio_active_ctx) {
                unix_audio_active_ctx = NULL;
                unix_audio_alert_sound = NULL;
                unix_audio_alert_pos = 0;
        }

        if (!ctx->wav)
                return;

        wav_write_header(ctx->wav, ctx->wav_samples);
        fclose(ctx->wav);
        ctx->wav = NULL;
}

bool unix_audio_alert_start(uint16_t alert_id)
{
        const struct alert_compat_sound *sound = alert_compat_find(alert_id);

        if (!sound || !unix_audio_active_ctx || !unix_audio_active_ctx->wav)
                return false;

        unix_audio_alert_sound = sound;
        unix_audio_alert_pos = 0;
        unix_audio_active_ctx->running = 1;
        unix_audio_active_ctx->silence_vbls = 0;
        unix_audio_active_ctx->stale_vbls = 0;
        unix_audio_active_ctx->timer_vbls = 0;
        return true;
}

void unix_audio_vsync(struct unix_audio_ctx *ctx, uint64_t wall_usec)
{
        int was_running = ctx->running;
        int page2 = 0;
        int gate_enabled = 0;
        int pb7_timer_output_enabled = 0;
        int pb7_square_wave = 0;
        int pb7_level = 1;
        int t1_running = 0;
        uint8_t via_ddrb = 0;
        uint8_t via_rb = 0;
        uint8_t volume = 0;
        uint16_t t1_latch = 0xffffu;
        uint32_t buffer_sig = 0;
        uint32_t even_sig = 0;
        uint32_t odd_sig = 0;
        uint32_t non_mid = 0;
        uint32_t absdev = 0;
        bool buffer_active;
        bool buffer_changed;
        bool timer_sound_active;
        bool buffer_sound_active;
        bool timer_service_pulse;
        bool sound_now_active;
        int effective_enabled;
        uint32_t t1_service_count;
        unsigned int soundbase;
        uint8_t *ram = ram_get_base();
        int16_t pcm[MAC_SOUND_FRAME_SAMPLES];
        struct unix_audio_buf_stats selected;

        if (unix_audio_alert_sound) {
                uint8_t volume = 0;

                if (!ctx->wav)
                        return;

                umac_get_sound_state(NULL, NULL, &volume);
                unix_audio_render_compat_frame(pcm, volume);
                fwrite(pcm, sizeof(pcm[0]), MAC_SOUND_FRAME_SAMPLES, ctx->wav);
                ctx->wav_samples += MAC_SOUND_FRAME_SAMPLES;
                return;
        }

        umac_get_sound_state(NULL, &page2, &volume);
        via_get_sound_output_state(&pb7_timer_output_enabled, &pb7_square_wave,
                                   &pb7_level, &t1_running, &t1_latch);
        via_get_debug_state(NULL, &via_ddrb, &via_rb, NULL, NULL);
        t1_service_count = via_debug_t1_service_count();
        soundbase = unix_audio_sound_buffer_offset(ram);
        unix_audio_analyze_base(ctx, ram, soundbase,
                                (ctx->prev_base == soundbase) ? ctx->prev_lane : -1,
                                &selected);
        buffer_active = selected.active;
        buffer_sig = selected.signature;
        even_sig = selected.even_sig;
        odd_sig = selected.odd_sig;
        non_mid = selected.non_mid;
        absdev = selected.absdev;
        gate_enabled = ((via_ddrb & 0x80u) != 0u) && ((via_rb & 0x80u) == 0u);
        timer_sound_active = pb7_timer_output_enabled && t1_running;
        timer_service_pulse = gate_enabled &&
                              (t1_service_count != ctx->last_t1_services);
        ctx->last_t1_services = t1_service_count;
        buffer_changed = (page2 != ctx->prev_page2) ||
                         (soundbase != ctx->prev_base) ||
                         (selected.lane != ctx->prev_lane) ||
                         (buffer_sig != ctx->prev_sig);
        ctx->prev_page2 = page2;
        ctx->prev_base = soundbase;
        ctx->prev_lane = selected.lane;
        ctx->prev_sig = buffer_sig;
        buffer_sound_active = buffer_active && gate_enabled;
        sound_now_active = buffer_sound_active || timer_sound_active;

        if (sound_now_active) {
                ctx->running = 1;
                ctx->silence_vbls = 0;
                ctx->stale_vbls = 0;
                ctx->timer_vbls = (timer_sound_active || timer_service_pulse) ?
                                  AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS : 0;
        } else if (ctx->running) {
                if (timer_service_pulse) {
                        ctx->timer_vbls = AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS;
                        ctx->silence_vbls = 0;
                        ctx->stale_vbls = 0;
                } else if (ctx->timer_vbls) {
                        ctx->timer_vbls--;
                        ctx->silence_vbls = 0;
                        ctx->stale_vbls = 0;
                } else if (!buffer_active) {
                        ctx->silence_vbls++;
                        if (ctx->silence_vbls >= AUDIO_GUEST_SILENCE_STOP_VBLS) {
                                ctx->running = 0;
                                ctx->silence_vbls = 0;
                                ctx->stale_vbls = 0;
                        }
                } else if (!buffer_changed) {
                        ctx->stale_vbls++;
                        if (ctx->stale_vbls >= AUDIO_GUEST_STALE_STOP_VBLS) {
                                ctx->running = 0;
                                ctx->silence_vbls = 0;
                                ctx->stale_vbls = 0;
                        }
                } else {
                        ctx->silence_vbls = 0;
                        ctx->stale_vbls = 0;
                }
        }

        effective_enabled = ctx->running ? 1 : 0;

        if (effective_enabled && !was_running)
                ctx->trace_frames_remaining = 24u;

        if (ctx->trace_frames_remaining) {
                uint8_t even_bytes[8];
                uint8_t odd_bytes[8];

                for (uint32_t i = 0; i < 8; i++) {
                        even_bytes[i] = ram[soundbase + (i * MAC_SOUND_INTERLEAVE_BYTES)];
                        odd_bytes[i] = ram[soundbase + (i * MAC_SOUND_INTERLEAVE_BYTES) + 1u];
                }

                fprintf(stderr,
                        "AUDIO TRACE n=%u eff=%d gate=%d run=%d p2=%d lane=%d sb=%08x"
                        " pb7o=%d sq=%d t1run=%d t1=%04x"
                        " sig=%08" PRIx32 " even=%08" PRIx32 " odd=%08" PRIx32
                        " nm=%" PRIu32 " abs=%" PRIu32
                        " e0=%02x%02x%02x%02x%02x%02x%02x%02x"
                        " o0=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                        ctx->trace_frames_remaining,
                        effective_enabled,
                        gate_enabled,
                        ctx->running,
                        page2,
                        selected.lane,
                        soundbase,
                        pb7_timer_output_enabled,
                        pb7_square_wave,
                        t1_running,
                        (unsigned int)t1_latch,
                        buffer_sig,
                        even_sig,
                        odd_sig,
                        non_mid,
                        absdev,
                        even_bytes[0], even_bytes[1], even_bytes[2], even_bytes[3],
                        even_bytes[4], even_bytes[5], even_bytes[6], even_bytes[7],
                        odd_bytes[0], odd_bytes[1], odd_bytes[2], odd_bytes[3],
                        odd_bytes[4], odd_bytes[5], odd_bytes[6], odd_bytes[7]);
                fflush(stderr);
                ctx->trace_frames_remaining--;
        }

        {
                static char last_curap[33];
                static int last_curap_valid;
                static uint32_t last_dbg_count_seen;
                static int last_dbg_valid;
                char curap[33] = {0};
                unsigned int alen = ram[0x910];

                if (alen > 31u)
                        alen = 31u;
                for (unsigned int i = 0; i < alen; i++) {
                        uint8_t c = ram[0x911 + i];
                        curap[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
                }

                if (!last_curap_valid || strcmp(curap, last_curap)) {
                        fprintf(stderr,
                                "CURAP change=\"%s\" syserr count=%" PRIu32
                                " last_code=%" PRIu32 " last_pc=%08" PRIx32 "\n",
                                curap, guest_syserror_count,
                                guest_last_syserror_code,
                                guest_last_syserror_pc);
                        fflush(stderr);
                        memcpy(last_curap, curap, sizeof(last_curap));
                        last_curap_valid = 1;
                }

                if (!last_dbg_valid || guest_dbg_count != last_dbg_count_seen) {
                        fprintf(stderr,
                                "DBG change count=%" PRIu32 " d0=%08" PRIx32
                                " a0=%08" PRIx32 " pc=%08" PRIx32 "\n",
                                guest_dbg_count, guest_dbg_last_d0,
                                guest_dbg_last_a0, guest_dbg_last_pc);
                        fflush(stderr);
                        last_dbg_count_seen = guest_dbg_count;
                        last_dbg_valid = 1;
                }

                if (++ctx->hb_count >= ctx->heartbeat_vsyncs) {
                        ctx->hb_count = 0;
                        printf("HB curap=\"%s\" syserr count=%" PRIu32
                               " last_code=%" PRIu32 " last_pc=%08" PRIx32 "\n",
                               curap, guest_syserror_count,
                               guest_last_syserror_code,
                               guest_last_syserror_pc);
                        printf("HB dbg count=%" PRIu32 " d0=%08" PRIx32
                               " a0=%08" PRIx32 " pc=%08" PRIx32 "\n",
                               guest_dbg_count, guest_dbg_last_d0,
                               guest_dbg_last_a0, guest_dbg_last_pc);
                        printf("HB fatal latched=%" PRIu32 " vec=%" PRIu32
                               " pc=%08" PRIx32 " op=%04" PRIx32
                               " sr=%04" PRIx32 " sp=%08" PRIx32 "\n",
                               guest_fatal_latched,
                               guest_fatal_vector,
                               guest_fatal_pc,
                               guest_fatal_opcode & 0xffffu,
                               guest_fatal_sr & 0xffffu,
                               guest_fatal_sp);
                        {
                        uint32_t guest_ticks =
                                ((uint32_t)ram[0x16a] << 24) |
                                ((uint32_t)ram[0x16b] << 16) |
                                ((uint32_t)ram[0x16c] << 8) |
                                ((uint32_t)ram[0x16d]);
                        static uint32_t prev_guest_ticks;
                        static uint64_t prev_wall_us;
                        uint64_t wall_dt = wall_usec - prev_wall_us;
                        uint32_t tick_dt = guest_ticks - prev_guest_ticks;
                        uint32_t expected = prev_wall_us ?
                                (uint32_t)((wall_dt * 60ull) / 1000000ull) : 0u;
                        printf("HB ticks=%" PRIu32 " delta=%" PRIu32
                               " wall_dt_us=%llu expected=%" PRIu32
                               " ratio=%u%%\n",
                               guest_ticks, tick_dt,
                               (unsigned long long)wall_dt, expected,
                               expected ? (unsigned)((tick_dt * 100u) / expected) : 0u);
                        prev_guest_ticks = guest_ticks;
                        prev_wall_us = wall_usec;
                        }
                        printf("HB sound p2=%d vol=%u gate=%d act=%d chg=%d nm=%" PRIu32
                       " absd=%" PRIu32 " sig=%08" PRIx32 " sb=%08x lane=%d eff=%d"
                       " even=%08" PRIx32 " odd=%08" PRIx32
                       " pb7o=%d sq=%d t1run=%d t1=%04x\n",
                       page2, (unsigned)volume, gate_enabled,
                       buffer_active ? 1 : 0, buffer_changed ? 1 : 0,
                       non_mid, absdev, buffer_sig, soundbase, selected.lane, effective_enabled,
                       even_sig, odd_sig,
                       pb7_timer_output_enabled,
                       pb7_square_wave,
                       t1_running,
                       (unsigned int)t1_latch);
                        fflush(stdout);
                }
        }

        if (!ctx->wav)
                return;

        if (!volume) {
                ctx->pb7_last_mode = -1;
                ctx->pb7_cycle_remainder = 0;
                ctx->pb7_cycles_until_edge = 0;
                memset(pcm, 0, sizeof(pcm));
        } else {
                unix_audio_pb7_sync(ctx, timer_sound_active, pb7_square_wave,
                                    pb7_level, t1_latch);
                for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                        uint8_t raw = effective_enabled
                                ? ram[soundbase + (i * MAC_SOUND_INTERLEAVE_BYTES) +
                                      (uint32_t)selected.lane]
                                : 0x80u;

                        raw = unix_audio_pb7_modulate_u8(ctx, raw, timer_sound_active,
                                                         pb7_square_wave, t1_latch);
                        raw = mac_apply_volume_u8(raw, volume);
                        pcm[i] = mac_u8_to_pcm(raw);
                }
        }

        fwrite(pcm, sizeof(pcm[0]), MAC_SOUND_FRAME_SAMPLES, ctx->wav);
        ctx->wav_samples += MAC_SOUND_FRAME_SAMPLES;
}
