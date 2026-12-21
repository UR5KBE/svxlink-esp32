/*
 * OpenSVX - audio path (I2S codec or built-in DAC/ADC) and Opus bridge
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "opensvx.h"

esp_err_t audio_init(const osvx_board_t *board);
esp_err_t audio_start(void);
void      audio_stop(void);
bool      audio_local_sending(void);
uint32_t  audio_local_frames_sent(void);
uint32_t  audio_remote_packets_received(void);
uint32_t  audio_remote_frames_decoded(void);
uint32_t  audio_remote_decode_errors(void);

/* Opus packet from the reflector (len == 0 -> flush). */
void audio_play_opus(const uint8_t *data, size_t len, void *arg);
