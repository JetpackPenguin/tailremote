#include "media_clock.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static void audio_clock_contract(void) {
    const int64_t anchor = 123456789;
    tr_media_audio_clock_t clock = {anchor, 0};
    for (uint64_t buffer = 0; buffer < 8100000ULL; buffer++) {
        int64_t pts = tr_media_audio_take(&clock, 512, 48000);
        CHECK(pts == anchor + (int64_t)(buffer * 32000ULL / 3ULL));
    }
    CHECK(tr_media_audio_take(&clock, 0, 48000) == anchor + 86400000000LL);

    clock = (tr_media_audio_clock_t){anchor + 90000000000LL, 0};
    uint64_t packet = 0;
    unsigned accumulated = 0;
    for (unsigned buffer = 0; buffer < 100001; buffer++) {
        unsigned left = 512;
        while (left) {
            unsigned take = left < 960 - accumulated ? left : 960 - accumulated;
            int64_t pts = tr_media_audio_take(&clock, take, 48000);
            if (!accumulated) CHECK(pts == anchor + 90000000000LL + (int64_t)(packet++ * 20000));
            accumulated = (accumulated + take) % 960;
            left -= take;
        }
    }
    printf("audio: 8100000 buffers, 24 hours, 0 us drift; 100001 split buffers passed\n");
}

static void video_clock_contract(void) {
    const uint64_t bases[] = {1000000ULL, 47721858000ULL, 95443717000ULL};
    const uint64_t offsets[] = {0, 250000, 100000, 100000, 250001, 266667};
    for (unsigned base = 0; base < sizeof(bases) / sizeof(bases[0]); base++) {
        uint64_t last = 0;
        uint32_t last_rtp = 0;
        for (unsigned frame = 0; frame < sizeof(offsets) / sizeof(offsets[0]); frame++) {
            uint64_t input = bases[base] + offsets[frame];
            uint64_t previous = last;
            uint64_t pts = tr_media_video_pts_us(&last, input);
            uint32_t rtp = (uint32_t)(pts * 9ULL / 100ULL);
            CHECK(pts >= input);
            if (frame) {
                CHECK(pts > previous);
                CHECK((int32_t)(rtp - last_rtp) > 0);
            } else {
                CHECK(pts == input);
            }
            last_rtp = rtp;
        }
        CHECK(last == bases[base] + offsets[5]);
    }
    printf("video: static repeat, delayed capture, equal timestamps and RTP wrap passed\n");
}

int main(void) {
    audio_clock_contract();
    video_clock_contract();
    return 0;
}
