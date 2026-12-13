/*
 * OpenSVX - Opus codec wrapper (48 kHz mono, 20 ms frames)
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t opus_codec_init(uint32_t sample_rate);
void      opus_codec_deinit(void);

int opus_codec_encode(const int16_t *pcm, int samples, uint8_t *out, size_t out_len);
int opus_codec_decode(const uint8_t *in, size_t len, int16_t *pcm, int max_samples);

uint32_t opus_codec_rate(void);
int      opus_codec_frame_samples(void);
