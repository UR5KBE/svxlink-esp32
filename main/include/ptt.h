/*
 * OpenSVX - PTT, squelch and LED control
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#include "opensvx.h"

esp_err_t ptt_init(const osvx_board_t *board);
void      ptt_set(bool tx);
bool      ptt_get(void);
bool      ptt_sql_open(void);
void      ptt_leds(bool rx_active, bool tx_active);
bool      ptt_physical_pressed(void);
