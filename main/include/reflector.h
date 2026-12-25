/*
 * OpenSVX - SvxReflector v2 client
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool     connected;
    bool     authenticated;
    bool     remote_tx;
    uint32_t tg;
    uint16_t client_id;
    int      nodes;
    int      last_error;
    char     talker[16];
    char     state[16];
} reflector_status_t;

esp_err_t reflector_init(void);
esp_err_t reflector_connect(void);
void      reflector_disconnect(void);
esp_err_t reflector_restart(void);

esp_err_t reflector_select_tg(uint32_t tg);
esp_err_t reflector_set_monitor(const uint32_t *tgs, int count);
void reflector_note_activity(void);

void reflector_get_status(reflector_status_t *st);
bool reflector_ready(void);
bool reflector_remote_tx(void);

/* Received Opus packet (len == 0 means "flush audio"). */
typedef void (*reflector_rx_cb_t)(const uint8_t *data, size_t len,
                                  uint16_t sequence, void *arg);
void reflector_set_rx_cb(reflector_rx_cb_t cb, void *arg);

/* Returns bytes sent or negative errno. */
int reflector_send_audio(const uint8_t *opus, size_t len);
int reflector_flush_audio(void);
int reflector_audio_flushed(void);
