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
    ESP_LOGI(TAG, "BOOT TEST: firmware started");
    ESP_LOGI(TAG, "BOOT TEST: Wi-Fi, radio, web and reflector are disabled");

    for (uint32_t counter = 1;; ++counter) {
        ESP_LOGI(TAG, "BOOT TEST: heartbeat %lu", (unsigned long)counter);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
