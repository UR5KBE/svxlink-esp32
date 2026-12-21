#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "dtmf.h"
#include "audio_resample.h"

#define SAMPLE_RATE 8000
#define PI 3.14159265358979323846

static char detected[16];
static size_t detected_count;

static void on_digit(char digit, void *arg)
{
    (void)arg;
    assert(detected_count < sizeof(detected));
    detected[detected_count++] = digit;
}

static void feed_tone(char digit, double duration_ms, int amplitude)
{
    static const double rows[] = {697, 770, 852, 941};
    static const double cols[] = {1209, 1336, 1477, 1633};
    static const char keys[4][4] = {
        {'1', '2', '3', 'A'},
        {'4', '5', '6', 'B'},
        {'7', '8', '9', 'C'},
        {'*', '0', '#', 'D'},
    };
    int row = -1;
    int col = -1;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (keys[r][c] == digit) {
                row = r;
                col = c;
            }
        }
    }
    assert(row >= 0 && col >= 0);

    size_t count = (size_t)(SAMPLE_RATE * duration_ms / 1000.0);
    int16_t block[256];
    size_t offset = 0;
    while (offset < count) {
        size_t n = count - offset;
        if (n > sizeof(block) / sizeof(block[0])) {
            n = sizeof(block) / sizeof(block[0]);
        }
        for (size_t i = 0; i < n; i++) {
            double t = (double)(offset + i) / SAMPLE_RATE;
            double sample = sin(2.0 * PI * rows[row] * t) +
                            sin(2.0 * PI * cols[col] * t);
            block[i] = (int16_t)(sample * amplitude);
        }
        dtmf_feed(block, n);
        offset += n;
    }
}

static void feed_silence(size_t count)
{
    int16_t silence[256] = {0};
    while (count > 0) {
        size_t n = count < 256 ? count : 256;
        dtmf_feed(silence, n);
        count -= n;
    }
}

int main(void)
{
    int16_t native[160];
    int16_t wideband[960];
    int16_t restored[160];
    int16_t native16[320];
    int16_t wideband16[960];
    int16_t restored16[320];
    int16_t dtmf_rate[160];
    for (int i = 0; i < 160; i++) {
        native[i] = (int16_t)(i * 100 - 8000);
    }
    audio_upsample_8k_to_48k(native, 160, wideband);
    assert(wideband[0] == native[0]);
    assert(wideband[6] == native[1]);
    assert(audio_downsample_48k_to_8k(wideband, 960, restored) == 160);
    assert(restored[0] >= native[0] && restored[0] <= native[1]);
    assert(restored[159] == native[159]);

    for (int i = 0; i < 320; i++) {
        native16[i] = 1000;
    }
    audio_upsample_16k_to_48k(native16, 320, wideband16);
    assert(wideband16[0] == 1000 && wideband16[959] == 1000);
    assert(audio_downsample_48k_to_16k(wideband16, 960, restored16) == 320);
    assert(restored16[0] == 1000 && restored16[319] == 1000);
    assert(audio_downsample_16k_to_8k(native16, 320, dtmf_rate) == 160);
    assert(dtmf_rate[0] == 1000 && dtmf_rate[159] == 1000);

    dtmf_init(on_digit, NULL);
    feed_tone('5', 120, 7000);
    assert(detected_count == 1 && detected[0] == '5');
    feed_tone('5', 120, 7000);
    assert(detected_count == 1);
    feed_silence(500);
    feed_tone('5', 120, 7000);
    assert(detected_count == 2 && detected[1] == '5');

    dtmf_reset();
    detected_count = 0;
    feed_tone('5', 120, 300);
    assert(detected_count == 0);

    dtmf_reset();
    detected_count = 0;
    int16_t noise[256];
    unsigned random_state = 1;
    for (int block = 0; block < 100; block++) {
        for (size_t i = 0; i < sizeof(noise) / sizeof(noise[0]); i++) {
            random_state = random_state * 1664525u + 1013904223u;
            noise[i] = (int16_t)((int)(random_state >> 16) - 32768);
        }
        dtmf_feed(noise, sizeof(noise) / sizeof(noise[0]));
    }
    assert(detected_count == 0);

    puts("DTMF detection tests passed");
    return 0;
}
