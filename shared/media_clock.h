#pragma once

#include <stdint.h>

typedef struct {
    int64_t anchor_pts_us;
    uint64_t frames_since_anchor;
} tr_media_audio_clock_t;

static inline int64_t tr_media_audio_take(tr_media_audio_clock_t *clock,
                                         uint64_t frames, uint32_t sample_rate) {
    int64_t pts_us = clock->anchor_pts_us +
        (int64_t)(clock->frames_since_anchor * 1000000ULL / sample_rate);
    clock->frames_since_anchor += frames;
    return pts_us;
}

static inline uint64_t tr_media_video_pts_us(uint64_t *last_pts_us, uint64_t pts_us) {
    uint64_t last_tick = *last_pts_us * 9ULL / 100ULL;
    if (pts_us * 9ULL / 100ULL <= last_tick) {
        pts_us = ((last_tick + 1ULL) * 100ULL + 8ULL) / 9ULL;
    }
    *last_pts_us = pts_us;
    return pts_us;
}
