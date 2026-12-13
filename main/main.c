#include "esp_log.h"
#include <string.h>
#include "esp_err.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "svx_config.h"
#include "svx_network.h"
#include "svx_radio.h"
#include "svx_reflector.h"
#include "svx_web.h"

static const char *TAG = "svxlink_esp32";

void app_main(void)
{
    ESP_LOGI(TAG, "Booting SVXLink ESP32 recovery firmware");

    if (nvs_flash_init() != ESP_OK) {
        esp_err_t erase_result = nvs_flash_erase();
        ESP_LOGW(TAG, "NVS init failed, erase=%s",
                 esp_err_to_name(erase_result));
        esp_err_t init_result = nvs_flash_init();
        ESP_LOGW(TAG, "NVS re-init=%s", esp_err_to_name(init_result));
    }

    svx_config_t config;
    svx_config_load(&config);

    if (config.ssid[0] == 0) {
        ESP_LOGI(TAG, "No Wi-Fi configuration: starting AP");
        bool ap_started = svx_network_start_ap("SVXLink-ESP32");
        ESP_LOGI(TAG, "Configuration AP start result=%s",
                 ap_started ? "OK" : "FAILED");
        if (!ap_started) {
            ESP_LOGE(TAG, "Cannot start configuration AP");
        }
    } else {
        ESP_LOGI(TAG, "Starting configured Wi-Fi");
        if (!svx_network_start(config.ssid, config.wifi_password)) {
            ESP_LOGE(TAG, "Cannot start configured Wi-Fi");
            svx_network_start_ap("SVXLink-ESP32");
        }
    }

    svx_web_start();
    ESP_LOGI(TAG, "Recovery web server started");
}
