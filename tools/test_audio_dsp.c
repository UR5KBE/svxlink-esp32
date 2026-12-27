#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "audio_dsp.h"

static double sine_rms(audio_dsp_t *dsp, int frequency)
{
    const double pi = 3.14159265358979323846;
    double sum = 0;
    for (int i = 0; i < 16000; i++) {
        int16_t pcm[1] = {
            (int16_t)lround(12000.0 * sin(2.0 * pi * frequency *
                                          (double)i / 16000.0))
        };
        audio_dsp_process_playback(dsp, pcm, 1, 70);
        if (i >= 8000) {
            sum += (double)pcm[0] * pcm[0];
        }
    }
    return sqrt(sum / 8000.0);
}

int main(void)
{
    const double pi = 3.14159265358979323846;
    audio_dsp_t dsp;
    audio_dsp_init(&dsp, 16000);

    assert(audio_dsp_process_adc(&dsp, 2048) == 0);

    int32_t peak = 0;
    int64_t total = 0;
    for (int i = 0; i < 16000; i++) {
        int raw = 2048 + (int)lround(120.0 * sin(2.0 * pi * 440.0 *
                                                (double)i / 16000.0));
        int16_t sample = audio_dsp_process_adc(&dsp, raw);
        int32_t magnitude = sample < 0 ? -(int32_t)sample : sample;
        if (magnitude > peak) peak = magnitude;
        total += magnitude;
    }
    assert(peak > 1000);
    assert(peak <= 30000);
    assert(total / 16000 > 100);

    for (int i = 0; i < 32000; i++) {
        int16_t sample = audio_dsp_process_adc(&dsp, 2048);
        assert(sample >= -30000 && sample <= 30000);
    }
    assert(audio_dsp_process_adc(&dsp, -100) >= -30000);
    assert(audio_dsp_process_adc(&dsp, 5000) <= 30000);

    audio_dsp_t playback;
    audio_dsp_init(&playback, 16000);
    double voice_rms = sine_rms(&playback, 1000);
    assert(voice_rms > 7000 && voice_rms < 10000);

    audio_dsp_init(&playback, 16000);
    assert(sine_rms(&playback, 100) < voice_rms * 0.6);
    audio_dsp_init(&playback, 16000);
    assert(sine_rms(&playback, 6000) < voice_rms * 0.4);

    int16_t loud[320];
    for (int i = 0; i < 320; i++) {
        loud[i] = (i & 1) ? INT16_MAX : INT16_MIN;
    }
    audio_dsp_init(&playback, 16000);
    audio_dsp_process_playback(&playback, loud, 320, 100);
    for (int i = 0; i < 320; i++) {
        assert(loud[i] > -32768 && loud[i] < 32767);
    }

    int16_t muted[320];
    for (int i = 0; i < 320; i++) muted[i] = 10000;
    audio_dsp_init(&playback, 16000);
    audio_dsp_process_playback(&playback, muted, 320, 0);
    for (int i = 0; i < 320; i++) assert(muted[i] == 0);

    playback.playback_hp_s1 = 100.0f;
    playback.playback_hp_s2 = -100.0f;
    playback.playback_lp_s1 = 100.0f;
    playback.playback_lp_s2 = -100.0f;
    audio_dsp_reset_playback(&playback);
    assert(playback.playback_hp_s1 == 0.0f);
    assert(playback.playback_hp_s2 == 0.0f);
    assert(playback.playback_lp_s1 == 0.0f);
    assert(playback.playback_lp_s2 == 0.0f);

    int16_t noise[320];
    audio_dsp_init(&playback, 16000);
    for (int i = 0; i < 320; i++) noise[i] = (int16_t)(i & 1 ? 300 : -300);
    assert(audio_dsp_gate_capture(&playback, noise, 320));
    assert(playback.capture_gate_gain > 0.3f);
    for (int i = 0; i < 320; i++) noise[i] = (int16_t)(i & 1 ? 84 : -84);
    assert(audio_dsp_gate_capture(&playback, noise, 320));
    assert(playback.capture_gate_gain > 0.0f);
    bool gate_closed = false;
    for (int frame = 0; frame < 40; frame++) {
        for (int i = 0; i < 320; i++) noise[i] = (int16_t)(i & 1 ? 84 : -84);
        gate_closed = !audio_dsp_gate_capture(&playback, noise, 320);
        if (gate_closed) break;
    }
    assert(gate_closed);

    int16_t voice[320];
    audio_dsp_reset_capture(&playback);
    for (int i = 0; i < 320; i++) {
        voice[i] = (int16_t)lround(4540.0 * sin(2.0 * pi *
                                                440.0 * i / 16000.0));
    }
    assert(audio_dsp_gate_capture(&playback, voice, 320));
    assert(playback.capture_gate_gain > 0.7f);

    audio_dsp_reset_playback(&playback);
    for (int i = 0; i < 320; i++) voice[i] = 300;
    assert(audio_dsp_gate_playback(&playback, voice, 320));
    assert(playback.playback_gate_gain > 0.3f);
    for (int i = 0; i < 320; i++) voice[i] = 84;
    assert(audio_dsp_gate_playback(&playback, voice, 320));
    assert(playback.playback_gate_gain > 0.0f);

    puts("audio DSP tests passed");
    return 0;
}
