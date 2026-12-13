#ifndef SVX_REFLECTOR_H
#define SVX_REFLECTOR_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "svx_config.h"

typedef void (*svx_opus_rx_cb_t)(const uint8_t *opus, size_t size);

typedef struct {
    char callsign[32];
    char password[SVX_CONFIG_STR_MAX];
    char host[SVX_CONFIG_STR_MAX];
    uint16_t port;
    uint32_t talk_group;
} svx_reflector_config_t;

void svx_reflector_start(const svx_reflector_config_t *config,
                         svx_opus_rx_cb_t opus_rx);
void svx_reflector_send_audio(const uint8_t *opus, size_t size);
bool svx_reflector_is_authenticated(void);

#endif
