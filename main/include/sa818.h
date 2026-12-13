/*
 * OpenSVX - SA818 / SA868 transceiver driver (UART)
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#include "opensvx.h"

esp_err_t sa818_init(const osvx_board_t *board);

/* Apply the transceiver part of the current configuration. */
esp_err_t sa818_apply(void);

esp_err_t sa818_set_group(int rx_hz, int tx_hz, int bw, int squelch,
                          int ctcss_tx, int ctcss_rx);
esp_err_t sa818_set_volume(int level);
esp_err_t sa818_set_hl(bool high);

esp_err_t sa818_command(const char *cmd, char *resp, size_t len, int timeout_ms);

bool sa818_present(void);
