#include "svx_web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "nvs_flash.h"

#include "svx_config.h"
#include "svx_network.h"
#include "svx_reflector.h"
#include "svx_radio.h"

static svx_config_t web_config;

static void hex_decode(char *value)
{
    char *src = value;
    char *dst = value;
    while (*src) {
        if (*src == '+') {
            *dst++ = ' ';
            ++src;
        } else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = {src[1], src[2], 0};
            *dst++ = (char)strtol(hex, NULL, 16);
            src += 3;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = 0;
}

static bool get_param(char *body, const char *name, char *value,
                      size_t value_size)
{
    char key[48];
    snprintf(key, sizeof(key), "%s=", name);
    char *match = strstr(body, key);
    if (match == NULL) {
        if (body[0] == 0) {
            return false;
        }
        snprintf(key, sizeof(key), "&%s=", name);
        match = strstr(body, key);
        if (match == NULL) {
            return false;
        }
        ++match;
    }
    match += strlen(name) + 1;
    char *end = strchr(match, '&');
    size_t length = end ? (size_t)(end - match) : strlen(match);
    if (length >= value_size) {
        length = value_size - 1;
    }
    memcpy(value, match, length);
    value[length] = 0;
    hex_decode(value);
    return true;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    char response[512];
    snprintf(response, sizeof(response),
             "{\"wifi\":%s,\"reflector\":%s,\"ptt\":%s}",
             svx_network_is_connected() ? "true" : "false",
             svx_reflector_is_authenticated() ? "true" : "false",
             svx_radio_get_ptt() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t config_get_handler(httpd_req_t *req)
{
    svx_config_load(&web_config);
    char response[2048];
    snprintf(response, sizeof(response),
             "{\"ssid\":\"%s\",\"reflector_host\":\"%s\",\"reflector_port\":%u,"
             "\"callsign\":\"%s\",\"talk_group\":%" PRIu32 ","
             "\"frequency_mhz\":%.3f,\"rx_ctcss\":%u,\"tx_ctcss\":%u,"
             "\"volume\":%u,\"ptt_gpio\":%d,\"uart_tx_gpio\":%d,"
             "\"uart_rx_gpio\":%d,\"audio_tx_dac_gpio\":%d,"
             "\"sql_gpio\":%d,\"pd_gpio\":%d,\"hl_gpio\":%d,"
             "\"audio_rx_adc_gpio\":%d,\"opus_bitrate\":%u}",
             web_config.ssid,
             web_config.reflector_host,
             web_config.reflector_port,
             web_config.callsign,
             web_config.talk_group,
             web_config.frequency_mhz,
             web_config.rx_ctcss,
             web_config.tx_ctcss,
             web_config.volume,
             web_config.ptt_gpio,
             web_config.uart_tx_gpio,
             web_config.uart_rx_gpio,
             web_config.audio_tx_dac_gpio,
             web_config.sql_gpio,
             web_config.pd_gpio,
             web_config.hl_gpio,
             web_config.audio_rx_adc_gpio,
             web_config.opus_bitrate);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t config_post_handler(httpd_req_t *req)
{
    if (req->content_len >= 4096) {
        httpd_resp_send_err(req, 413,
                            "Configuration too large");
        return ESP_FAIL;
    }
    char *body = calloc(1, req->content_len + 1);
    if (body == NULL) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        free(body);
        return ESP_FAIL;
    }
    body[received] = 0;
    svx_config_load(&web_config);

    char value[96];
#define APPLY_STR(name, field) \
    do { if (get_param(body, name, value, sizeof(value))) strlcpy(field, value, sizeof(field)); } while (0)
    APPLY_STR("ssid", web_config.ssid);
    APPLY_STR("wifi_password", web_config.wifi_password);
    APPLY_STR("reflector_host", web_config.reflector_host);
    APPLY_STR("callsign", web_config.callsign);
    APPLY_STR("reflector_password", web_config.reflector_password);
    APPLY_STR("sa818_model", web_config.sa818_model);
    if (get_param(body, "reflector_port", value, sizeof(value))) {
        web_config.reflector_port = (uint16_t)strtoul(value, NULL, 10);
    }
    if (get_param(body, "talk_group", value, sizeof(value))) {
        web_config.talk_group = (uint32_t)strtoul(value, NULL, 10);
    }
    if (get_param(body, "ptt_gpio", value, sizeof(value))) {
        web_config.ptt_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "sql_gpio", value, sizeof(value))) {
        web_config.sql_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "pd_gpio", value, sizeof(value))) {
        web_config.pd_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "hl_gpio", value, sizeof(value))) {
        web_config.hl_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "uart_tx_gpio", value, sizeof(value))) {
        web_config.uart_tx_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "uart_rx_gpio", value, sizeof(value))) {
        web_config.uart_rx_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "audio_tx_dac_gpio", value, sizeof(value))) {
        web_config.audio_tx_dac_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "audio_rx_adc_gpio", value, sizeof(value))) {
        web_config.audio_rx_adc_gpio = (int)strtol(value, NULL, 10);
    }
    if (get_param(body, "frequency_mhz", value, sizeof(value))) {
        web_config.frequency_mhz = strtod(value, NULL);
    }
    if (get_param(body, "rx_ctcss", value, sizeof(value))) {
        web_config.rx_ctcss = (uint8_t)strtoul(value, NULL, 10);
    }
    if (get_param(body, "tx_ctcss", value, sizeof(value))) {
        web_config.tx_ctcss = (uint8_t)strtoul(value, NULL, 10);
    }
    if (get_param(body, "volume", value, sizeof(value))) {
        web_config.volume = (uint8_t)strtoul(value, NULL, 10);
    }
    if (get_param(body, "opus_bitrate", value, sizeof(value))) {
        web_config.opus_bitrate = (uint8_t)strtoul(value, NULL, 10);
    }

#undef APPLY_STR

    bool saved = svx_config_save(&web_config);
    free(body);
    httpd_resp_set_type(req, "text/plain");
    if (saved) {
        httpd_resp_send(req, "Saved. Rebooting...", HTTPD_RESP_USE_STRLEN);
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    httpd_resp_send(req, "Save failed", HTTPD_RESP_USE_STRLEN);
    return ESP_FAIL;
}

static esp_err_t ota_post_handler(httpd_req_t *req)
{
    if (req->content_len <= 0 ||
        req->content_len > 0x1F0000) {
        httpd_resp_send_err(req, 413, "Firmware is too large");
        return ESP_FAIL;
    }

    const esp_partition_t *update =
        esp_ota_get_next_update_partition(NULL);
    if (update == NULL) {
        httpd_resp_send_err(req, 500,
                            "OTA partition is not configured");
        return ESP_FAIL;
    }

    esp_ota_handle_t handle = 0;
    if (esp_ota_begin(update, OTA_SIZE_UNKNOWN, &handle) != ESP_OK) {
        httpd_resp_send_err(req, 500, "Cannot begin OTA update");
        return ESP_FAIL;
    }

    int received = 0;
    int total = 0;
    char buffer[2048];
    bool valid = true;
    while (total < req->content_len) {
        received = httpd_req_recv(
            req, buffer,
            req->content_len - total > (int)sizeof(buffer)
                ? (int)sizeof(buffer)
                : req->content_len - total);
        if (received <= 0) {
            valid = false;
            break;
        }
        if (esp_ota_write(handle, buffer, received) != ESP_OK) {
            valid = false;
            break;
        }
        total += received;
    }

    if (!valid || esp_ota_end(handle) != ESP_OK ||
        esp_ota_set_boot_partition(update) != ESP_OK) {
        esp_ota_abort(handle);
        httpd_resp_send_err(req, 500, "Firmware update failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "Firmware accepted. Rebooting...", HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

static esp_err_t root_handler(httpd_req_t *req)
{
    static const char page[] =
        "<!doctype html><html><head><meta name=viewport "
        "content='width=device-width,initial-scale=1'>"
        "<title>SVXLink ESP32</title><style>"
        "body{font-family:sans-serif;max-width:760px;margin:auto;padding:16px}"
        "label{display:grid;grid-template-columns:220px 1fr;margin:6px 0}"
        "input,button{padding:8px}fieldset{margin:12px 0}</style></head>"
        "<body><h1>SVXLink ESP32 node</h1><div id=status></div>"
        "<form id=config>"
        "<fieldset><legend>Wi-Fi</legend>"
        "<label>SSID<input name=ssid></label>"
        "<label>Password<input name=wifi_password type=password></label></fieldset>"
        "<fieldset><legend>Reflector v2</legend>"
        "<label>Host<input name=reflector_host></label>"
        "<label>TCP/UDP port<input name=reflector_port type=number></label>"
        "<label>Callsign<input name=callsign></label>"
        "<label>Password<input name=reflector_password type=password></label>"
        "<label>Talk group<input name=talk_group type=number></label></fieldset>"
        "<fieldset><legend>SA818 / SA868</legend>"
        "<label>Model<input name=sa818_model></label>"
        "<label>Frequency MHz<input name=frequency_mhz type=number step=.001></label>"
        "<label>RX CTCSS<input name=rx_ctcss type=number></label>"
        "<label>TX CTCSS<input name=tx_ctcss type=number></label>"
        "<label>Volume 0-8<input name=volume type=number min=0 max=8></label></fieldset>"
        "<fieldset><legend>GPIO and audio</legend>"
        "<label>PTT GPIO<input name=ptt_gpio type=number></label>"
        "<label>Squelch GPIO<input name=sql_gpio type=number></label>"
        "<label>Power-down GPIO<input name=pd_gpio type=number></label>"
        "<label>High-low GPIO<input name=hl_gpio type=number></label>"
        "<label>UART TX GPIO<input name=uart_tx_gpio type=number></label>"
        "<label>UART RX GPIO<input name=uart_rx_gpio type=number></label>"
        "<label>Audio TX DAC GPIO<input name=audio_tx_dac_gpio type=number></label>"
        "<label>Audio RX ADC GPIO<input name=audio_rx_adc_gpio type=number></label>"
        "<label>Opus kbps<input name=opus_bitrate type=number min=6 max=24></label></fieldset>"
        "<button type=submit>Save and reboot</button></form>"
        "<fieldset><legend>Firmware update</legend>"
        "<input id=firmware type=file accept='.bin'>"
        "<button id=ota type=button>Flash firmware.bin</button>"
        "<div id=ota_status></div></fieldset>"
        "<script>"
        "async function refresh(){let s=await(await fetch('/api/status')).json();"
        "document.querySelector('#status').textContent='Wi-Fi '+(s.wifi?'OK':'down')+' | Reflector '+(s.reflector?'connected':'down')+' | PTT '+(s.ptt?'TX':'RX');}"
        "async function load(){let c=await(await fetch('/api/config')).json();"
        "for(let e of document.querySelectorAll('#config [name]'))if(c[e.name]!=null)e.value=c[e.name];}"
        "document.querySelector('#ota').onclick=async()=>{let f=document.querySelector('#firmware').files[0];"
        "if(!f){alert('Select a firmware binary');return;}if(!confirm('Flash '+f.name+' and reboot?'))return;"
        "document.querySelector('#ota_status').textContent='Uploading...';"
        "let r=await fetch('/api/ota',{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});"
        "document.querySelector('#ota_status').textContent=await r.text();};"
        "document.querySelector('#config').onsubmit=async e=>{e.preventDefault();"
        "let r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(new FormData(e.target))});"
        "alert(await r.text());};load();refresh();setInterval(refresh,3000);"
        "</script></body></html>";
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

void svx_web_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) != ESP_OK) {
        return;
    }
    httpd_uri_t uris[] = {
        {.uri="/", .method=HTTP_GET, .handler=root_handler},
        {.uri="/api/status", .method=HTTP_GET, .handler=status_handler},
        {.uri="/api/config", .method=HTTP_GET, .handler=config_get_handler},
        {.uri="/api/config", .method=HTTP_POST, .handler=config_post_handler},
        {.uri="/api/ota", .method=HTTP_POST, .handler=ota_post_handler}
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        httpd_register_uri_handler(server, &uris[i]);
    }
}
