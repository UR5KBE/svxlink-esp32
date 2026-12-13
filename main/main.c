#include "esp_log.h"
#include <string.h>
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
    if (nvs_flash_init() != ESP_OK) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    svx_config_t config;
    svx_config_load(&config);

    if (config.ssid[0] == 0) {
        svx_network_start_ap("SVXLink-ESP32");
    } else {
        svx_network_start(config.ssid, config.wifi_password);
    }

    svx_web_start();

    if (!svx_radio_init(&config)) {
        ESP_LOGE(TAG, "Radio/Opus initialization failed");
    }

    svx_reflector_config_t reflector = {0};
    strlcpy(reflector.callsign, config.callsign,
            sizeof(reflector.callsign));
    strlcpy(reflector.password, config.reflector_password,
            sizeof(reflector.password));
    strlcpy(reflector.host, config.reflector_host,
            sizeof(reflector.host));
    reflector.port = config.reflector_port;
    reflector.talk_group = config.talk_group;
    svx_reflector_start(&reflector, svx_radio_on_network_audio);

    ESP_LOGI(TAG, "SVXLink ESP32 node started");
}
