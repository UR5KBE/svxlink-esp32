/*
 * OpenSVX - audio path (I2S codec or built-in DAC/ADC) and Opus bridge
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "opensvx.h"

typedef struct {
    uint32_t local_frames_sent;
    uint32_t local_frames_dropped;
    uint32_t local_send_errors;
    uint32_t local_encode_errors;
    uint32_t local_audio_peak;
    uint32_t local_audio_avg_abs;
    uint32_t adc_read_errors;
    uint32_t remote_packets_received;
    uint32_t remote_packets_dropped;
    uint32_t remote_frames_decoded;
    uint32_t remote_decode_errors;
    uint32_t playback_samples_dropped;
} audio_stats_t;

esp_err_t audio_init(const osvx_board_t *board);
esp_err_t audio_start(void);
void      audio_stop(void);
void      audio_get_stats(audio_stats_t *stats);
bool      audio_local_sending(void);
uint32_t  audio_local_frames_sent(void);
uint32_t  audio_remote_packets_received(void);
uint32_t  audio_remote_frames_decoded(void);
uint32_t  audio_remote_decode_errors(void);

/* Opus packet from the reflector (len == 0 -> flush). */
void audio_play_opus(const uint8_t *data, size_t len,
                     uint16_t sequence, void *arg);
