/*
 * OpenSVX - persistent settings (NVS + JSON)
 */
#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "esp_err.h"

#include "opensvx.h"

esp_err_t settings_init(void);

const osvx_config_t *settings_get(void);
osvx_config_t       *settings_mut(void);

esp_err_t settings_save(void);
esp_err_t settings_reload(void);
void      settings_factory_reset(void);

/* Profile selected in config with GPIO overrides applied. */
const osvx_board_t *settings_board(void);
const osvx_board_t *settings_profile(void);

const char *settings_device_id(void);
const char *settings_ap_ssid(void);
const char *settings_ap_password(void);

const char *settings_web_user(void);
bool        settings_web_check(const char *user, const char *pass);
esp_err_t   settings_web_set_password(const char *user, const char *pass);
bool        settings_web_is_default(void);

/* JSON (used by the web API). Secrets are masked unless requested. */
void      settings_to_json(cJSON *root, bool include_secrets);
esp_err_t settings_from_json(const cJSON *root);
