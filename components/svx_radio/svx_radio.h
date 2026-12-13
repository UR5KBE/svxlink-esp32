#ifndef SVX_RADIO_H
#define SVX_RADIO_H

#include <stdint.h>
#include <stddef.h>

#include "svx_config.h"

typedef void (*svx_radio_rx_cb_t)(const uint8_t *opus, size_t size);

bool svx_radio_init(const svx_config_t *config);
void svx_radio_set_ptt(bool enabled);
bool svx_radio_get_ptt(void);
void svx_radio_on_network_audio(const uint8_t *opus, size_t size);

#endif
