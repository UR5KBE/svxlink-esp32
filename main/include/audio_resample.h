#pragma once

#include <stddef.h>
#include <stdint.h>

void audio_upsample_8k_to_48k(const int16_t *input, size_t input_samples,
                             int16_t *output);
size_t audio_downsample_48k_to_8k(const int16_t *input, size_t input_samples,
                                 int16_t *output);
void audio_upsample_16k_to_48k(const int16_t *input, size_t input_samples,
                              int16_t *output);
size_t audio_downsample_48k_to_16k(const int16_t *input, size_t input_samples,
                                  int16_t *output);
size_t audio_downsample_16k_to_8k(const int16_t *input, size_t input_samples,
                                 int16_t *output);
