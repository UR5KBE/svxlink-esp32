/*
 * OpenSVX - Wi-Fi manager
 *
 * Station mode with automatic reconnect, SNTP time sync, and a recovery AP
 * that starts if the station cannot connect (or if no SSID is configured).
 */
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_sntp.h"

#include "opensvx.h"
#include "settings.h"
#include "wifi_mgr.h"

static const char *TAG = OSVX_TAG;

static esp_netif_t     *s_sta_netif;
static esp_netif_t     *s_ap_netif;
static esp_timer_handle_t s_retry_timer;
static esp_timer_handle_t s_fallback_timer;
static volatile bool    s_connected;
static volatile bool    s_ap_mode;
static char             s_ip[20] = "0.0.0.0";
static bool             s_started;

static void sntp_start(void)
{
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (!s_connected) {
        ESP_LOGI(TAG, "Wi-Fi reconnect");
        esp_wifi_connect();
    }
}

static void fallback_cb(void *arg)
{
    (void)arg;
    const osvx_config_t *cfg = settings_get();
    if (!s_connected && !s_ap_mode && cfg->ap_fallback) {
        ESP_LOGW(TAG, "STA not connected, starting recovery AP");
        wifi_mgr_start_ap();
    }
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;

    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            esp_wifi_connect();
            break;

        case WIFI_EVENT_STA_CONNECTED:
            ESP_LOGI(TAG, "Wi-Fi associated");
            break;

        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *ev = (wifi_event_sta_disconnected_t *)data;
            s_connected = false;
            strcpy(s_ip, "0.0.0.0");
            ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d)", ev ? ev->reason : -1);
            if (!s_ap_mode) {
                esp_timer_stop(s_retry_timer);
                esp_timer_start_once(s_retry_timer, 5 * 1000 * 1000);
            }
            break;
        }

        case WIFI_EVENT_AP_START:
            s_ap_mode = true;
            ESP_LOGI(TAG, "Recovery AP started: %s", settings_ap_ssid());
            break;

        case WIFI_EVENT_AP_STOP:
            s_ap_mode = false;
            break;

        default:
            break;
        }
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        s_connected = true;
        esp_timer_stop(s_fallback_timer);
        ESP_LOGI(TAG, "Got IP %s", s_ip);
        sntp_start();
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
        ip_event_ap_staipassigned_t *ev = (ip_event_ap_staipassigned_t *)data;
        ESP_LOGI(TAG, "AP client " IPSTR, IP2STR(&ev->ip));
    }
}

static esp_err_t ensure_netif(void)
{
    if (s_sta_netif == NULL) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
    }
    if (s_ap_netif == NULL) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }
    return (s_sta_netif && s_ap_netif) ? ESP_OK : ESP_FAIL;
}

esp_err_t wifi_mgr_init(void)
{
    if (s_started) {
        return ESP_OK;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                               event_handler, NULL));
    ESP_ERROR_CHECK(ensure_netif());

    const esp_timer_create_args_t retry_args = {
        .callback = retry_cb,
        .name = "wifi_retry",
    };
    ESP_ERROR_CHECK(esp_timer_create(&retry_args, &s_retry_timer));

    const esp_timer_create_args_t fb_args = {
        .callback = fallback_cb,
        .name = "wifi_fallback",
    };
    ESP_ERROR_CHECK(esp_timer_create(&fb_args, &s_fallback_timer));

    s_started = true;

    const osvx_config_t *cfg = settings_get();
    if (cfg->wifi_ssid[0] != '\0') {
        ESP_LOGI(TAG, "Connecting to Wi-Fi \"%s\"", cfg->wifi_ssid);
        wifi_mgr_connect(cfg->wifi_ssid, cfg->wifi_pass);
        if (cfg->ap_fallback) {
            esp_timer_start_once(s_fallback_timer,
                                 (uint64_t)CONFIG_OSVX_AP_FALLBACK_SECONDS * 1000000ULL);
        }
    } else {
        ESP_LOGW(TAG, "No Wi-Fi SSID configured, starting AP");
        wifi_mgr_start_ap();
    }

    return ESP_OK;
}

esp_err_t wifi_mgr_connect(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t wc = {0};
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", ssid);
    snprintf((char *)wc.sta.password, sizeof(wc.sta.password), "%s",
             pass != NULL ? pass : "");
    wc.sta.threshold.authmode = wc.sta.password[0] ? WIFI_AUTH_WPA2_PSK
                                                   : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = wc.sta.password[0] != '\0';

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    return ESP_OK;
}

esp_err_t wifi_mgr_start_ap(void)
{
    const char *ssid = settings_ap_ssid();
    const char *pass = settings_ap_password();

    wifi_config_t wc = {0};
    snprintf((char *)wc.ap.ssid, sizeof(wc.ap.ssid), "%s", ssid);
    wc.ap.ssid_len = strlen(ssid);
    wc.ap.channel = 6;
    wc.ap.max_connection = 4;
    if (pass != NULL && strlen(pass) >= 8) {
        snprintf((char *)wc.ap.password, sizeof(wc.ap.password), "%s", pass);
        wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc.ap.authmode = WIFI_AUTH_OPEN;
    }
    wc.ap.pmf_cfg.required = false;

    ESP_ERROR_CHECK(ensure_netif());
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    s_ap_mode = true;
    strcpy(s_ip, "192.168.4.1");
    ESP_LOGW(TAG, "Recovery AP: ssid=\"%s\" pass=\"%s\" -> http://192.168.4.1/",
             ssid, pass);
    return ESP_OK;
}

bool wifi_mgr_is_connected(void)
{
    return s_connected;
}

bool wifi_mgr_is_ap(void)
{
    return s_ap_mode;
}

int wifi_mgr_rssi(void)
{
    wifi_ap_record_t ap = {0};
    if (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}

void wifi_mgr_ip(char *out, size_t len)
{
    snprintf(out, len, "%s", s_ap_mode ? "192.168.4.1" : s_ip);
}

void wifi_mgr_status_json(char *out, size_t len)
{
    const osvx_config_t *cfg = settings_get();
    int rssi = 0;
    wifi_ap_record_t ap = {0};
    if (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        rssi = ap.rssi;
    }
    snprintf(out, len,
             "\"wifi\":{\"connected\":%s,\"ap\":%s,\"ip\":\"%s\",\"ssid\":\"%s\","
             "\"rssi\":%d}",
             s_connected ? "true" : "false", s_ap_mode ? "true" : "false",
             s_ap_mode ? "192.168.4.1" : s_ip, cfg->wifi_ssid, rssi);
}
