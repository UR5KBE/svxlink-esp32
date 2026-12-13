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
    ESP_LOGI(TAG, "Recovery Wi-Fi/web firmware starting");

    if (nvs_flash_init() != ESP_OK) {
        esp_err_t erase_result = nvs_flash_erase();
        ESP_LOGW(TAG, "NVS init failed, erase=%s",
                 esp_err_to_name(erase_result));
        nvs_flash_init();
    }

    svx_config_t config;
    svx_config_load(&config);

    if (!svx_network_start_ap("SVXLink-ESP32")) {
        ESP_LOGE(TAG, "Cannot start configuration AP");
    }

    svx_web_start();
    ESP_LOGI(TAG, "Recovery AP and web server started");
}
