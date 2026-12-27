/*
 * OpenSVX - radio input conditioning
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float dc_alpha;
    float dc_state;
    float hp_s1;
    float hp_s2;
    float limiter_gain;
    float capture_lp_s1;
    float capture_lp_s2;
    float capture_gate_gain;
    float playback_hp_s1;
    float playback_hp_s2;
    float playback_lp_s1;
    float playback_lp_s2;
    float playback_gate_gain;
    int initialized;
} audio_dsp_t;

void audio_dsp_init(audio_dsp_t *dsp, uint32_t sample_rate);
int16_t audio_dsp_process_adc(audio_dsp_t *dsp, int raw_sample);
void audio_dsp_process_playback(audio_dsp_t *dsp, int16_t *pcm, int samples,
                                int volume);
void audio_dsp_reset_playback(audio_dsp_t *dsp);
void audio_dsp_reset_capture(audio_dsp_t *dsp);
bool audio_dsp_gate_capture(audio_dsp_t *dsp, int16_t *pcm, int samples);
bool audio_dsp_gate_playback(audio_dsp_t *dsp, int16_t *pcm, int samples);
