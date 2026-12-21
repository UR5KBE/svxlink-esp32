/*
 * OpenSVX - DTMF detector
 *
 * Eight Goertzel filters over 25 ms blocks of 8 kHz audio. A digit must be
 * spectrally dominant in two consecutive blocks and disappear for two blocks
 * before the same digit can be reported again.
 */
#include <math.h>
#include <string.h>

#include "dtmf.h"

#define DTMF_RATE   8000
#define DTMF_BLOCK  205        /* ~25.6 ms */
#define DTMF_FREQS  8
#define DTMF_PI     3.14159265358979323846f

static const float k_freq[DTMF_FREQS] = {
    697.0f, 770.0f, 852.0f, 941.0f,       /* rows 0..3 */
    1209.0f, 1336.0f, 1477.0f, 1633.0f,   /* cols 0..3 */
};

static const char k_map[4][4] = {
    { '1', '2', '3', 'A' },
    { '4', '5', '6', 'B' },
    { '7', '8', '9', 'C' },
    { '*', '0', '#', 'D' },
};

static float    s_coeff[DTMF_FREQS];
static int16_t  s_block[DTMF_BLOCK];
static size_t   s_fill;
static char     s_last;
static int      s_release;
static char     s_candidate;
static int      s_candidate_blocks;

static dtmf_cb_t s_cb;
static void     *s_arg;

void dtmf_init(dtmf_cb_t cb, void *arg)
{
    s_cb = cb;
    s_arg = arg;
    for (int i = 0; i < DTMF_FREQS; i++) {
        float w = 2.0f * DTMF_PI * k_freq[i] / (float)DTMF_RATE;
        s_coeff[i] = 2.0f * cosf(w);
    }
    dtmf_reset();
}

void dtmf_reset(void)
{
    s_fill = 0;
    s_last = 0;
    s_release = 0;
    s_candidate = 0;
    s_candidate_blocks = 0;
}

static char detect_block(void)
{
    float power[DTMF_FREQS];
    double total = 0.0;

    for (size_t i = 0; i < DTMF_BLOCK; i++) {
        total += (double)s_block[i] * s_block[i];
    }
    if (total < 3.0e7) {          /* ~ -40 dBFS over the block */
        return 0;
    }

    for (int f = 0; f < DTMF_FREQS; f++) {
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (size_t i = 0; i < DTMF_BLOCK; i++) {
            s0 = s_coeff[f] * s1 - s2 + (float)s_block[i];
            s2 = s1;
            s1 = s0;
        }
        power[f] = s1 * s1 + s2 * s2 - s_coeff[f] * s1 * s2;
        if (power[f] < 0.0f) {
            power[f] = 0.0f;
        }
    }

    int row = 0, col = 0;
    float row_second = 0.0f, col_second = 0.0f;
    for (int i = 1; i < 4; i++) {
        if (power[i] > power[row]) {
            row_second = power[row];
            row = i;
        } else if (power[i] > row_second) {
            row_second = power[i];
        }
        if (power[4 + i] > power[4 + col]) {
            col_second = power[4 + col];
            col = i;
        } else if (power[4 + i] > col_second) {
            col_second = power[4 + i];
        }
    }

    float limit = (float)total * 0.05f;
    if (power[row] < limit || power[4 + col] < limit) {
        return 0;
    }

    /* Reject broadband/noisy blocks without a clear row and column. */
    if (power[row] < row_second * 6.3f ||
        power[4 + col] < col_second * 6.3f) {
        return 0;
    }

    /* Twist check: neither tone may dominate by more than ~8 dB. */
    float lo = power[row];
    float hi = power[4 + col];
    if (lo > hi * 6.3f || hi > lo * 6.3f) {
        return 0;
    }
    return k_map[row][col];
}

static void process_block(void)
{
    char digit = detect_block();
    if (digit == 0) {
        s_candidate = 0;
        s_candidate_blocks = 0;
        if (s_release < 2) {
            s_release++;
        } else {
            s_last = 0;
        }
        return;
    }

    if (digit != s_candidate) {
        s_candidate = digit;
        s_candidate_blocks = 1;
        return;
    }
    if (s_candidate_blocks < 2) {
        s_candidate_blocks++;
    }
    if (s_candidate_blocks < 2) {
        return;
    }
    if (digit == s_last) {
        return;
    }
    s_last = digit;
    s_release = 0;
    if (s_cb) {
        s_cb(digit, s_arg);
    }
}

void dtmf_feed(const int16_t *pcm, size_t samples)
{
    if (pcm == NULL) {
        return;
    }
    for (size_t i = 0; i < samples; i++) {
        s_block[s_fill++] = pcm[i];
        if (s_fill >= DTMF_BLOCK) {
            process_block();
            s_fill = 0;
        }
    }
}
