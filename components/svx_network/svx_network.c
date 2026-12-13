#include "svx_network.h"

#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "svx_network";
static bool connected;
static EventGroupHandle_t events;
#define WIFI_CONNECTED BIT0
#define WIFI_FAILED BIT1

static void wifi_handler(void *arg, esp_event_base_t base,
                         int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        connected = false;
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        connected = true;
        xEventGroupSetBits(events, WIFI_CONNECTED);
        ESP_LOGI(TAG, "Wi-Fi connected");
    }
}

bool svx_network_start(const char *ssid, const char *password)
{
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&init) != ESP_OK) {
        return false;
    }
    events = xEventGroupCreate();
    esp_event_handler_instance_t instance;
    esp_event_handler_instance_register(WIFI_EVENT,
                                        ESP_EVENT_ANY_ID,
                                        wifi_handler, NULL, &instance);
    esp_event_handler_instance_register(IP_EVENT,
                                        IP_EVENT_STA_GOT_IP,
                                        wifi_handler, NULL, &instance);

    wifi_config_t wifi = {0};
    strlcpy((char *)wifi.sta.ssid, ssid, sizeof(wifi.sta.ssid));
    strlcpy((char *)wifi.sta.password, password,
            sizeof(wifi.sta.password));
    wifi.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi);
    esp_wifi_start();
    return true;
}

bool svx_network_is_connected(void)
{
    return connected;
}

bool svx_network_start_ap(const char *ssid)
{
    ESP_LOGI(TAG, "AP stage 1: netif init");
    esp_err_t err = esp_netif_init();
    ESP_LOGI(TAG, "AP stage 2: netif init result=%s", esp_err_to_name(err));

    err = esp_event_loop_create_default();
    ESP_LOGI(TAG, "AP stage 3: event loop result=%s", esp_err_to_name(err));

    esp_netif_t *netif = esp_netif_create_default_wifi_ap();
    ESP_LOGI(TAG, "AP stage 4: netif=%p", netif);
    if (netif == NULL) {
        return false;
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_LOGI(TAG, "AP stage 5: wifi init");
    err = esp_wifi_init(&init);
    ESP_LOGI(TAG, "AP stage 6: wifi init result=%s", esp_err_to_name(err));
    if (err != ESP_OK) {
        return false;
    }
    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(ssid);
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ESP_LOGI(TAG, "AP stage 7: set mode");
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    ESP_LOGI(TAG, "AP stage 8: set mode result=%s", esp_err_to_name(err));
    err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    ESP_LOGI(TAG, "AP stage 9: set config result=%s", esp_err_to_name(err));
    err = esp_wifi_start();
    ESP_LOGI(TAG, "AP stage 10: wifi start result=%s", esp_err_to_name(err));
    if (err != ESP_OK) {
        return false;
    }
    connected = false;
    return true;
}
