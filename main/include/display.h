/*
 * OpenSVX - optional SPI status display (ILI9341 / ST7735)
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

esp_err_t display_init(void);
void      display_start(void);
void      display_stop(void);
bool      display_present(void);
