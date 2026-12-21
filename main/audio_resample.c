#include "audio_resample.h"

void audio_upsample_8k_to_48k(const int16_t *input, size_t input_samples,
                             int16_t *output)
{
    if (input == NULL || output == NULL) {
        return;
    }

    for (size_t i = 0; i < input_samples; i++) {
        int32_t current = input[i];
        int32_t next = i + 1 < input_samples ? input[i + 1] : current;
        for (int phase = 0; phase < 6; phase++) {
            output[i * 6 + (size_t)phase] =
                (int16_t)(current + (next - current) * phase / 6);
        }
    }
}

size_t audio_downsample_48k_to_8k(const int16_t *input, size_t input_samples,
                                 int16_t *output)
{
    if (input == NULL || output == NULL) {
        return 0;
    }

    size_t output_samples = input_samples / 6;
    for (size_t i = 0; i < output_samples; i++) {
        int32_t sum = 0;
        for (size_t phase = 0; phase < 6; phase++) {
            sum += input[i * 6 + phase];
        }
        output[i] = (int16_t)(sum / 6);
    }
    return output_samples;
}

void audio_upsample_16k_to_48k(const int16_t *input, size_t input_samples,
                              int16_t *output)
{
    if (input == NULL || output == NULL) {
        return;
    }

    for (size_t i = 0; i < input_samples; i++) {
        int32_t current = input[i];
        int32_t next = i + 1 < input_samples ? input[i + 1] : current;
        for (int phase = 0; phase < 3; phase++) {
            output[i * 3 + (size_t)phase] =
                (int16_t)(current + (next - current) * phase / 3);
        }
    }
}

size_t audio_downsample_48k_to_16k(const int16_t *input, size_t input_samples,
                                  int16_t *output)
{
    if (input == NULL || output == NULL) {
        return 0;
    }

    size_t output_samples = input_samples / 3;
    for (size_t i = 0; i < output_samples; i++) {
        int32_t sum = (int32_t)input[i * 3] + input[i * 3 + 1] +
                      input[i * 3 + 2];
        output[i] = (int16_t)(sum / 3);
    }
    return output_samples;
}

size_t audio_downsample_16k_to_8k(const int16_t *input, size_t input_samples,
                                 int16_t *output)
{
    if (input == NULL || output == NULL) {
        return 0;
    }

    size_t output_samples = input_samples / 2;
    for (size_t i = 0; i < output_samples; i++) {
        int32_t sum = (int32_t)input[i * 2] + input[i * 2 + 1];
        output[i] = (int16_t)(sum / 2);
    }
    return output_samples;
}
