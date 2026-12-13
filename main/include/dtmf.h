/*
 * OpenSVX - DTMF detector (Goertzel)
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*dtmf_cb_t)(char digit, void *arg);

void dtmf_init(dtmf_cb_t cb, void *arg);
void dtmf_reset(void);

/* Feed 8 kHz mono PCM. */
void dtmf_feed(const int16_t *pcm, size_t samples);
