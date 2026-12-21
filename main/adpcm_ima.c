#include "adpcm_ima.h"

#include <limits.h>
#include <string.h>

static const int s_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
    13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
};

static const int s_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8,
};

static size_t encoded_size(size_t samples)
{
    if (samples == 0) {
        return 0;
    }
    return 4 + samples / 2;
}

static int clamp_predictor(int value)
{
    if (value > INT16_MAX) return INT16_MAX;
    if (value < INT16_MIN) return INT16_MIN;
    return value;
}

static uint8_t encode_sample(int sample, int *predictor, int *index)
{
    int step = s_step_table[*index];
    int diff = sample - *predictor;
    uint8_t code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }

    int delta = step >> 3;
    if (diff >= step) {
        code |= 4;
        diff -= step;
        delta += step;
    }
    if (diff >= (step >> 1)) {
        code |= 2;
        diff -= step >> 1;
        delta += step >> 1;
    }
    if (diff >= (step >> 2)) {
        code |= 1;
        delta += step >> 2;
    }

    *predictor = clamp_predictor(*predictor + ((code & 8) ? -delta : delta));
    *index += s_index_table[code];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return code;
}

static int decode_sample(uint8_t code, int *predictor, int *index)
{
    int step = s_step_table[*index];
    int delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;

    *predictor = clamp_predictor(*predictor + ((code & 8) ? -delta : delta));
    *index += s_index_table[code & 0x0f];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return *predictor;
}

size_t adpcm_ima_encode(const int16_t *pcm, size_t samples,
                        uint8_t *encoded, size_t capacity)
{
    size_t bytes = encoded_size(samples);
    if (pcm == NULL || encoded == NULL || bytes == 0 || capacity < bytes) {
        return 0;
    }

    int predictor = pcm[0];
    int index = 0;
    encoded[0] = (uint8_t)(predictor & 0xff);
    encoded[1] = (uint8_t)((unsigned)predictor >> 8);
    encoded[2] = 0;
    encoded[3] = 0;
    memset(encoded + 4, 0, bytes - 4);

    for (size_t i = 1; i < samples; i++) {
        uint8_t code = encode_sample(pcm[i], &predictor, &index);
        size_t byte_index = 4 + (i - 1) / 2;
        if ((i & 1) != 0) {
            encoded[byte_index] = code;
        } else {
            encoded[byte_index] |= (uint8_t)(code << 4);
        }
    }
    return bytes;
}

size_t adpcm_ima_decode(const uint8_t *encoded, size_t encoded_len,
                        int16_t *pcm, size_t samples)
{
    size_t expected = encoded_size(samples);
    if (encoded == NULL || pcm == NULL || expected == 0 ||
        encoded_len != expected || encoded[2] > 88) {
        return 0;
    }

    int predictor = (int16_t)((uint16_t)encoded[0] |
                              ((uint16_t)encoded[1] << 8));
    int index = encoded[2];
    pcm[0] = (int16_t)predictor;

    for (size_t i = 1; i < samples; i++) {
        size_t byte_index = 4 + (i - 1) / 2;
        uint8_t code = (i & 1) ? (encoded[byte_index] & 0x0f)
                               : (encoded[byte_index] >> 4);
        pcm[i] = (int16_t)decode_sample(code, &predictor, &index);
    }
    return samples;
}
