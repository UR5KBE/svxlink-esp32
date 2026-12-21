#pragma once

#include <stddef.h>
#include <stdint.h>

#define ADPCM_IMA_FRAME_SAMPLES 320
#define ADPCM_IMA_FRAME_BYTES 164

size_t adpcm_ima_encode(const int16_t *pcm, size_t samples,
                        uint8_t *encoded, size_t capacity);
size_t adpcm_ima_decode(const uint8_t *encoded, size_t encoded_len,
                        int16_t *pcm, size_t samples);
