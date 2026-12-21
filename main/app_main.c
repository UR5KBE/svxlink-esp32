/*
 * OpenSVX - application entry point
 *
 * Boot order:
 *   1. NVS + settings
 *   2. board, PTT/LED, display
 *   3. SA818 transceiver
 *   4. audio engine + Opus
 *   5. Wi-Fi (station with recovery AP)
 *   6. SvxReflector client
 *   7. web UI, OTA, serial console
 */
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "audio.h"
#include "cli.h"
#include "display.h"
#include "opensvx.h"
#include "ota.h"
#include "ptt.h"
#include "reflector.h"
#include "sa818.h"
#include "settings.h"
#include "web_server.h"
#include "wifi_mgr.h"

static const char *TAG = OSVX_TAG;

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void app_main(void)
{
    ESP_LOGI(TAG, "OpenSVX %s starting", OSVX_VERSION);

    init_nvs();

    esp_err_t err = settings_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings init failed: %s", esp_err_to_name(err));
    }
    ota_init();

    const osvx_board_t *board = settings_board();
    ESP_LOGI(TAG, "board profile: %s (%s), audio=%s", board->name,
             board->variant,
             board->audio == OSVX_AUDIO_I2S ? "I2S" :
             board->audio == OSVX_AUDIO_DAC_ADC ? "DAC/ADC" : "none");

    esp_err_t ptt_err = ptt_init(board);
    if (ptt_err != ESP_OK) {
        ESP_LOGW(TAG, "PTT setup incomplete");
    }

    if (display_init() == ESP_OK) {
        display_start();
    }

    if (board->trx_tx >= 0 && board->trx_rx >= 0) {
        err = sa818_init(board);
        if (err == ESP_OK && sa818_present()) {
            err = sa818_apply();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "SA818 configuration failed: %s",
                         esp_err_to_name(err));
            }
        } else if (err != ESP_OK) {
            ESP_LOGW(TAG, "SA818 initialization failed: %s",
                     esp_err_to_name(err));
        }
    } else {
        ESP_LOGW(TAG, "no SA818 UART configured for this profile");
    }

    if (ptt_err == ESP_OK && audio_init(board) == ESP_OK) {
        reflector_set_rx_cb(audio_play_opus, NULL);
        if (audio_start() != ESP_OK) {
            ESP_LOGE(TAG, "cannot start audio tasks");
        }
    } else {
        ESP_LOGW(TAG, "audio unavailable, running control-only");
    }

    wifi_mgr_init();

    reflector_init();
    reflector_set_rx_cb(audio_play_opus, NULL);
    reflector_connect();

    web_server_start();
    cli_init();

    ESP_LOGI(TAG, "startup complete");

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
