/*
 * OpenSVX - OTA update
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

esp_err_t ota_init(void);

esp_err_t ota_begin(void);
esp_err_t ota_write(const void *data, size_t len);
esp_err_t ota_finish(void);
void      ota_abort(void);

bool      ota_is_active(void);
