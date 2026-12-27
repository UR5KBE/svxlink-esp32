/*
 * OpenSVX - radio input conditioning
 */
#include <math.h>
#include <string.h>

#include "audio_dsp.h"

#define HP_B0  0.95124542f
#define HP_B1 -1.90249084f
#define HP_B2  0.95124542f
#define HP_A1 -1.90011242f
#define HP_A2  0.90486927f
#define ADC_TO_PCM_GAIN 16
#define PCM_LIMIT 30000.0f
#define LIMIT_RELEASE 0.000780945f
#define DC_HALF_LIFE_S 0.25f

/* Voice-band conditioning for the 16 kHz radio playback path. */
#define PLAYBACK_HP_B0  0.96722729f
#define PLAYBACK_HP_B1 -1.93445457f
#define PLAYBACK_HP_B2  0.96722729f
#define PLAYBACK_HP_A1 -1.93338023f
#define PLAYBACK_HP_A2  0.93552890f
#define PLAYBACK_LP_B0  0.27025817f
#define PLAYBACK_LP_B1  0.54051634f
#define PLAYBACK_LP_B2  0.27025817f
#define PLAYBACK_LP_A1 -0.09203807f
#define PLAYBACK_LP_A2  0.17307075f
#define PLAYBACK_LIMIT_KNEE 24576.0f
#define PLAYBACK_LIMIT_RANGE (32767.0f - PLAYBACK_LIMIT_KNEE)
#define CAPTURE_LP_B0 0.22711796f
#define CAPTURE_LP_B1 0.45423593f
#define CAPTURE_LP_B2 0.22711796f
#define CAPTURE_LP_A1 -0.27666461f
#define CAPTURE_LP_A2 0.18513647f
#define GATE_LOW 100.0f
#define GATE_HIGH 500.0f
#define GATE_ATTACK 0.75f
#define GATE_RELEASE 0.16f

static float biquad(float input, float b0, float b1, float b2,
                    float a1, float a2, float *s1, float *s2)
{
    float output = b0 * input + *s1;
    *s1 = b1 * input - a1 * output + *s2;
    *s2 = b2 * input - a2 * output;
    return output;
}

void audio_dsp_init(audio_dsp_t *dsp, uint32_t sample_rate)
{
    if (dsp == NULL || sample_rate == 0) {
        return;
    }

    memset(dsp, 0, sizeof(*dsp));
    dsp->dc_alpha = 1.0f - expf(-1.0f /
                                ((float)sample_rate *
                                 (DC_HALF_LIFE_S / logf(2.0f))));
    dsp->limiter_gain = 1.0f;
}

int16_t audio_dsp_process_adc(audio_dsp_t *dsp, int raw_sample)
{
    if (dsp == NULL) {
        return 0;
    }
    if (raw_sample < 0) raw_sample = 0;
    if (raw_sample > 4095) raw_sample = 4095;

    float input = (float)raw_sample;
    if (!dsp->initialized) {
        dsp->dc_state = input;
        dsp->initialized = 1;
        return 0;
    }

    dsp->dc_state += dsp->dc_alpha * (input - dsp->dc_state);
    float x = (input - dsp->dc_state) * ADC_TO_PCM_GAIN;
    float hp = HP_B0 * x + dsp->hp_s1;
    dsp->hp_s1 = HP_B1 * x - HP_A1 * hp + dsp->hp_s2;
    dsp->hp_s2 = HP_B2 * x - HP_A2 * hp;
    hp = biquad(hp, CAPTURE_LP_B0, CAPTURE_LP_B1,
                CAPTURE_LP_B2, CAPTURE_LP_A1, CAPTURE_LP_A2,
                &dsp->capture_lp_s1, &dsp->capture_lp_s2);

    float magnitude = fabsf(hp);
    float target_gain = magnitude > PCM_LIMIT ? PCM_LIMIT / magnitude : 1.0f;
    dsp->limiter_gain = fminf(target_gain, dsp->limiter_gain +
                              LIMIT_RELEASE * (1.0f - dsp->limiter_gain));
    float output = hp * dsp->limiter_gain;
    if (output > INT16_MAX) output = INT16_MAX;
    if (output < INT16_MIN) output = INT16_MIN;
    return (int16_t)lroundf(output);
}

void audio_dsp_process_playback(audio_dsp_t *dsp, int16_t *pcm, int samples,
                                int volume)
{
    if (dsp == NULL || pcm == NULL || samples <= 0) {
        return;
    }

    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    float gain = (float)volume / 70.0f;

    for (int i = 0; i < samples; i++) {
        float sample = (float)pcm[i] * gain;
        sample = biquad(sample, PLAYBACK_HP_B0, PLAYBACK_HP_B1,
                        PLAYBACK_HP_B2, PLAYBACK_HP_A1, PLAYBACK_HP_A2,
                        &dsp->playback_hp_s1, &dsp->playback_hp_s2);
        sample = biquad(sample, PLAYBACK_LP_B0, PLAYBACK_LP_B1,
                        PLAYBACK_LP_B2, PLAYBACK_LP_A1, PLAYBACK_LP_A2,
                        &dsp->playback_lp_s1, &dsp->playback_lp_s2);

        float magnitude = fabsf(sample);
        if (magnitude > PLAYBACK_LIMIT_KNEE) {
            float excess = magnitude - PLAYBACK_LIMIT_KNEE;
            magnitude = PLAYBACK_LIMIT_KNEE +
                        PLAYBACK_LIMIT_RANGE * excess /
                        (PLAYBACK_LIMIT_RANGE + excess);
            sample = copysignf(magnitude, sample);
        }
        pcm[i] = (int16_t)lroundf(sample);
    }
}

void audio_dsp_reset_playback(audio_dsp_t *dsp)
{
    if (dsp == NULL) {
        return;
    }
    dsp->playback_hp_s1 = 0.0f;
    dsp->playback_hp_s2 = 0.0f;
    dsp->playback_lp_s1 = 0.0f;
    dsp->playback_lp_s2 = 0.0f;
    dsp->playback_gate_gain = 0.0f;
}

void audio_dsp_reset_capture(audio_dsp_t *dsp)
{
    if (dsp == NULL) {
        return;
    }
    dsp->dc_state = 0.0f;
    dsp->initialized = 0;
    dsp->hp_s1 = 0.0f;
    dsp->hp_s2 = 0.0f;
    dsp->capture_lp_s1 = 0.0f;
    dsp->capture_lp_s2 = 0.0f;
    dsp->limiter_gain = 1.0f;
    dsp->capture_gate_gain = 0.0f;
}

static bool gate_audio(float *gain_state, int16_t *pcm, int samples)
{
    if (gain_state == NULL || pcm == NULL || samples <= 0) {
        return false;
    }

    uint64_t sum_abs = 0;
    for (int i = 0; i < samples; i++) {
        int32_t sample = pcm[i];
        sum_abs += (uint32_t)(sample < 0 ? -sample : sample);
    }
    float average = (float)sum_abs / (float)samples;
    float normalized = (average - GATE_LOW) / (GATE_HIGH - GATE_LOW);
    if (normalized < 0.0f) normalized = 0.0f;
    if (normalized > 1.0f) normalized = 1.0f;
    float target_gain = normalized * normalized * (3.0f - 2.0f * normalized);
    float coefficient = target_gain > *gain_state ? GATE_ATTACK : GATE_RELEASE;
    float start_gain = *gain_state;
    *gain_state += coefficient * (target_gain - *gain_state);

    float gain_delta = *gain_state - start_gain;
    for (int i = 0; i < samples; i++) {
        float progress = (float)(i + 1) / (float)samples;
        pcm[i] = (int16_t)lroundf((float)pcm[i] *
                                  (start_gain + gain_delta * progress));
    }

    return *gain_state >= 0.01f;
}

bool audio_dsp_gate_capture(audio_dsp_t *dsp, int16_t *pcm, int samples)
{
    return dsp != NULL &&
           gate_audio(&dsp->capture_gate_gain, pcm, samples);
}

bool audio_dsp_gate_playback(audio_dsp_t *dsp, int16_t *pcm, int samples)
{
    return dsp != NULL &&
           gate_audio(&dsp->playback_gate_gain, pcm, samples);
}
