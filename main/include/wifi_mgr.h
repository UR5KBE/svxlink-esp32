/*
 * OpenSVX - Wi-Fi station + recovery access point
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

esp_err_t wifi_mgr_init(void);
esp_err_t wifi_mgr_connect(const char *ssid, const char *pass);
esp_err_t wifi_mgr_start_ap(void);

bool wifi_mgr_is_connected(void);
bool wifi_mgr_is_ap(void);
int  wifi_mgr_rssi(void);

/* Fills "a.b.c.d", or "0.0.0.0" when not connected. */
void wifi_mgr_ip(char *out, size_t len);
void wifi_mgr_status_json(char *out, size_t len);
