#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "adpcm_ima.h"

#define PI 3.14159265358979323846

int main(void)
{
    int16_t input[ADPCM_IMA_FRAME_SAMPLES];
    int16_t output[ADPCM_IMA_FRAME_SAMPLES];
    uint8_t encoded[ADPCM_IMA_FRAME_BYTES];

    for (size_t i = 0; i < ADPCM_IMA_FRAME_SAMPLES; i++) {
        double t = (double)i / 16000.0;
        input[i] = (int16_t)(12000.0 * sin(2.0 * PI * 440.0 * t));
    }

    assert(adpcm_ima_encode(input, ADPCM_IMA_FRAME_SAMPLES, encoded,
                            sizeof(encoded)) == ADPCM_IMA_FRAME_BYTES);
    assert(adpcm_ima_encode(input, ADPCM_IMA_FRAME_SAMPLES, encoded,
                            sizeof(encoded) - 1) == 0);
    assert(adpcm_ima_decode(encoded, sizeof(encoded), output,
                            ADPCM_IMA_FRAME_SAMPLES) ==
           ADPCM_IMA_FRAME_SAMPLES);
    assert(output[0] == input[0]);

    int64_t squared_error = 0;
    for (size_t i = 0; i < ADPCM_IMA_FRAME_SAMPLES; i++) {
        int32_t error = (int32_t)input[i] - output[i];
        squared_error += (int64_t)error * error;
    }
    double rms_error = sqrt((double)squared_error / ADPCM_IMA_FRAME_SAMPLES);
    assert(rms_error < 1500.0);

    assert(adpcm_ima_decode(encoded, sizeof(encoded) - 1, output,
                            ADPCM_IMA_FRAME_SAMPLES) == 0);
    encoded[2] = 89;
    assert(adpcm_ima_decode(encoded, sizeof(encoded), output,
                            ADPCM_IMA_FRAME_SAMPLES) == 0);

    puts("IMA ADPCM codec tests passed");
    return 0;
}
