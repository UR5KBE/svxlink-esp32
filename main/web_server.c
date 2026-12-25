/*
 * OpenSVX - HTTP server
 *
 * Session cookie + PBKDF2 password (see settings.c). State-changing calls
 * must carry "X-OSVX-Request: 1" to block cross-site requests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "opensvx.h"
#include "audio.h"
#include "ota.h"
#include "ptt.h"
#include "reflector.h"
#include "sa818.h"
#include "settings.h"
#include "web_server.h"
#include "wifi_mgr.h"

static const char *TAG = OSVX_TAG;

#define SESSION_COUNT   8
#define SESSION_TTL_S   (60 * 60)
#define MAX_BODY        8192
#define OTA_CHUNK       8192

typedef struct {
    char    token[33];
    int64_t expires;
} session_t;

static session_t s_sessions[SESSION_COUNT];
static httpd_handle_t s_server;

/* ------------------------------------------------------------------ */
/* Embedded assets                                                     */
/* ------------------------------------------------------------------ */

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");
extern const uint8_t app_js_start[]     asm("_binary_app_js_start");
extern const uint8_t app_js_end[]       asm("_binary_app_js_end");
extern const uint8_t style_css_start[]  asm("_binary_style_css_start");
extern const uint8_t style_css_end[]    asm("_binary_style_css_end");

/* ------------------------------------------------------------------ */
/* Sessions                                                            */
/* ------------------------------------------------------------------ */

static int64_t now_s(void)
{
    return esp_timer_get_time() / 1000000;
}

static void session_clear_all(void)
{
    memset(s_sessions, 0, sizeof(s_sessions));
}

static const char *session_create(void)
{
    int slot = -1;
    for (int i = 0; i < SESSION_COUNT; i++) {
        if (s_sessions[i].token[0] == '\0' || s_sessions[i].expires < now_s()) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = 0;
    }
    uint8_t raw[16];
    for (int i = 0; i < 16; i += 4) {
        uint32_t r = esp_random();
        memcpy(raw + i, &r, 4);
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        s_sessions[slot].token[i * 2] = hex[raw[i] >> 4];
        s_sessions[slot].token[i * 2 + 1] = hex[raw[i] & 0x0F];
    }
    s_sessions[slot].token[32] = '\0';
    s_sessions[slot].expires = now_s() + SESSION_TTL_S;
    return s_sessions[slot].token;
}

static bool session_valid(const char *token)
{
    if (token == NULL || token[0] == '\0') {
        return false;
    }
    for (int i = 0; i < SESSION_COUNT; i++) {
        if (s_sessions[i].token[0] != '\0' &&
            strcmp(s_sessions[i].token, token) == 0 &&
            s_sessions[i].expires >= now_s()) {
            return true;
        }
    }
    return false;
}

static bool request_auth(httpd_req_t *req)
{
    char cookie[192];
    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof(cookie)) != ESP_OK) {
        return false;
    }
    const char *p = strstr(cookie, "OSVXSESSION=");
    if (p == NULL) {
        return false;
    }
    p += strlen("OSVXSESSION=");
    char token[33];
    size_t n = 0;
    while (p[n] && p[n] != ';' && n < sizeof(token) - 1) {
        token[n] = p[n];
        n++;
    }
    token[n] = '\0';
    return session_valid(token);
}

static bool request_csrf(httpd_req_t *req)
{
    char hdr[8];
    return httpd_req_get_hdr_value_str(req, "X-OSVX-Request", hdr, sizeof(hdr)) == ESP_OK &&
           strcmp(hdr, "1") == 0;
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static esp_err_t send_json(httpd_req_t *req, cJSON *root, const char *status)
{
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == NULL) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    if (status != NULL) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
    cJSON_free(text);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", false);
    cJSON_AddStringToObject(r, "error", msg);
    return send_json(req, r, status);
}

static int read_body(httpd_req_t *req, char *buf, size_t len)
{
    size_t total = 0;
    size_t want = req->content_len < len - 1 ? req->content_len : len - 1;

    while (total < want) {
        int n = httpd_req_recv(req, buf + total, want - total);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
    }
    buf[total] = '\0';
    return (int)total;
}

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(600));
    esp_restart();
}

/* ------------------------------------------------------------------ */
/* Static files                                                        */
/* ------------------------------------------------------------------ */

static esp_err_t handle_file(httpd_req_t *req, const uint8_t *start,
                             const uint8_t *end, const char *type)
{
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)start, end - start);
}

static esp_err_t h_index(httpd_req_t *req)
{
    return handle_file(req, index_html_start, index_html_end, "text/html");
}

static esp_err_t h_appjs(httpd_req_t *req)
{
    return handle_file(req, app_js_start, app_js_end, "application/javascript");
}

static esp_err_t h_style(httpd_req_t *req)
{
    return handle_file(req, style_css_start, style_css_end, "text/css");
}

/* ------------------------------------------------------------------ */
/* Auth endpoints                                                      */
/* ------------------------------------------------------------------ */

static esp_err_t h_login(httpd_req_t *req)
{
    /* The browser UI always sends this header, so a cross-site form cannot
     * log the user into an attacker-controlled session. */
    if (!request_csrf(req)) {
        return send_error(req, "403 Forbidden", "missing X-OSVX-Request");
    }

    char body[512];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "400 Bad Request", "empty body");
    }

    /* Simple brute-force throttle: five failures lock the form for 30 s. */
    static int64_t lock_until;
    static int failures;
    if (esp_timer_get_time() < lock_until) {
        return send_error(req, "429 Too Many Requests", "try again later");
    }

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return send_error(req, "400 Bad Request", "bad json");
    }
    const cJSON *user = cJSON_GetObjectItemCaseSensitive(root, "user");
    const cJSON *pass = cJSON_GetObjectItemCaseSensitive(root, "pass");
    bool ok = cJSON_IsString(user) && cJSON_IsString(pass) &&
              settings_web_check(user->valuestring, pass->valuestring);
    cJSON_Delete(root);

    if (!ok) {
        if (++failures >= 5) {
            failures = 0;
            lock_until = esp_timer_get_time() + 30 * 1000 * 1000;
            ESP_LOGW(TAG, "web login locked for 30 s");
        }
        vTaskDelay(pdMS_TO_TICKS(700));
        return send_error(req, "401 Unauthorized", "invalid credentials");
    }
    failures = 0;

    const char *token = session_create();
    char cookie[128];
    snprintf(cookie, sizeof(cookie),
             "OSVXSESSION=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%d",
             token, SESSION_TTL_S);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddBoolToObject(r, "default_password", settings_web_is_default());
    return send_json(req, r, NULL);
}

static esp_err_t h_logout(httpd_req_t *req)
{
    char cookie[192];
    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof(cookie)) == ESP_OK) {
        const char *p = strstr(cookie, "OSVXSESSION=");
        if (p != NULL) {
            p += strlen("OSVXSESSION=");
            for (int i = 0; i < SESSION_COUNT; i++) {
                size_t n = strlen(s_sessions[i].token);
                if (n > 0 && strncmp(p, s_sessions[i].token, n) == 0) {
                    s_sessions[i].token[0] = '\0';
                }
            }
        }
    }
    httpd_resp_set_hdr(req, "Set-Cookie",
                       "OSVXSESSION=; Path=/; HttpOnly; Max-Age=0");
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r, NULL);
}

/* ------------------------------------------------------------------ */
/* API                                                                 */
/* ------------------------------------------------------------------ */

static esp_err_t h_status(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }

    reflector_status_t st;
    reflector_get_status(&st);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    settings_to_json(r, false);

    cJSON_AddNumberToObject(r, "uptime", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(r, "heap", (double)esp_get_free_heap_size());
    cJSON_AddBoolToObject(r, "default_password", settings_web_is_default());
    cJSON_AddNumberToObject(r, "reset_reason", esp_reset_reason());
    cJSON_AddBoolToObject(r, "sa818", sa818_present());

    cJSON *radio = cJSON_AddObjectToObject(r, "radio");
    const osvx_board_t *board = settings_board();
    cJSON_AddNumberToObject(radio, "sql_gpio", board->sql);
    cJSON_AddNumberToObject(radio, "ptt_gpio", board->ptt);
    cJSON_AddBoolToObject(radio, "sql_open", ptt_sql_open());
    cJSON_AddBoolToObject(radio, "ptt_active", ptt_get());
    cJSON_AddBoolToObject(radio, "local_audio", audio_local_sending());
    audio_stats_t audio_stats;
    audio_get_stats(&audio_stats);
    cJSON_AddNumberToObject(radio, "local_frames_sent",
                            audio_stats.local_frames_sent);
    cJSON_AddNumberToObject(radio, "local_frames_dropped",
                            audio_stats.local_frames_dropped);
    cJSON_AddNumberToObject(radio, "local_send_errors",
                            audio_stats.local_send_errors);
    cJSON_AddNumberToObject(radio, "local_encode_errors",
                            audio_stats.local_encode_errors);
    cJSON_AddNumberToObject(radio, "local_audio_peak",
                            audio_stats.local_audio_peak);
    cJSON_AddNumberToObject(radio, "local_audio_avg_abs",
                            audio_stats.local_audio_avg_abs);
    cJSON_AddNumberToObject(radio, "adc_read_errors",
                            audio_stats.adc_read_errors);
    cJSON_AddNumberToObject(radio, "remote_packets_received",
                            audio_stats.remote_packets_received);
    cJSON_AddNumberToObject(radio, "remote_packets_dropped",
                            audio_stats.remote_packets_dropped);
    cJSON_AddNumberToObject(radio, "remote_frames_decoded",
                            audio_stats.remote_frames_decoded);
    cJSON_AddNumberToObject(radio, "remote_decode_errors",
                            audio_stats.remote_decode_errors);
    cJSON_AddNumberToObject(radio, "playback_samples_dropped",
                            audio_stats.playback_samples_dropped);

    cJSON *wifi = cJSON_AddObjectToObject(r, "wifi");
    cJSON_AddBoolToObject(wifi, "connected", wifi_mgr_is_connected());
    cJSON_AddBoolToObject(wifi, "ap", wifi_mgr_is_ap());
    cJSON_AddStringToObject(wifi, "ssid", settings_get()->wifi_ssid);
    char ip[20];
    wifi_mgr_ip(ip, sizeof(ip));
    cJSON_AddStringToObject(wifi, "ip", ip);
    cJSON_AddNumberToObject(wifi, "rssi", wifi_mgr_rssi());

    cJSON *rf = cJSON_AddObjectToObject(r, "reflector");
    cJSON_AddBoolToObject(rf, "connected", st.connected);
    cJSON_AddBoolToObject(rf, "authenticated", st.authenticated);
    cJSON_AddBoolToObject(rf, "remote_tx", st.remote_tx);
    cJSON_AddStringToObject(rf, "state", st.state);
    cJSON_AddNumberToObject(rf, "tg", st.tg);
    cJSON_AddNumberToObject(rf, "nodes", st.nodes);
    cJSON_AddStringToObject(rf, "talker", st.talker);
    cJSON_AddNumberToObject(rf, "last_error", st.last_error);

    return send_json(req, r, NULL);
}

static esp_err_t h_config_get(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    settings_to_json(r, false);

    cJSON *boards = cJSON_AddArrayToObject(r, "boards");
    for (int i = 0; i < osvx_board_count(); i++) {
        const osvx_board_t *b = osvx_board_at(i);
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", b->name);
        cJSON_AddStringToObject(item, "variant", b->variant);
        cJSON_AddItemToArray(boards, item);
    }
    cJSON_AddBoolToObject(r, "sa818", sa818_present());
    return send_json(req, r, NULL);
}

static esp_err_t h_config_post(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }
    if (!request_csrf(req)) {
        return send_error(req, "403 Forbidden", "missing X-OSVX-Request");
    }

    /* Static: MAX_BODY is as large as the whole httpd task stack. The server
     * handles one request at a time, so a shared buffer is safe. */
    static char body[MAX_BODY];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "400 Bad Request", "empty body");
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return send_error(req, "400 Bad Request", "bad json");
    }

    osvx_config_t old = *settings_get();
    esp_err_t err = settings_from_json(root);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return send_error(req, "400 Bad Request", "invalid config");
    }

    const osvx_config_t *cfg = settings_get();
    bool reboot = strcmp(old.board, cfg->board) != 0 ||
                  strcmp(old.server, cfg->server) != 0 ||
                  old.port != cfg->port ||
                  strcmp(old.wifi_ssid, cfg->wifi_ssid) != 0 ||
                  strcmp(old.wifi_pass, cfg->wifi_pass) != 0 ||
                  memcmp(old.gpio, cfg->gpio, sizeof(old.gpio)) != 0 ||
                  old.trx_rx_hz != cfg->trx_rx_hz ||
                  old.trx_tx_hz != cfg->trx_tx_hz ||
                  old.trx_bw != cfg->trx_bw ||
                  old.trx_squelch != cfg->trx_squelch ||
                  old.trx_ctcss_tx != cfg->trx_ctcss_tx ||
                  old.trx_ctcss_rx != cfg->trx_ctcss_rx;

    if (old.tg != cfg->tg) {
        if (reflector_select_tg(cfg->tg) != ESP_OK) {
            return send_error(req, "503 Service Unavailable",
                              "config saved; failed to select talkgroup");
        }
    }
    if (!reboot) {
        if (reflector_set_monitor(cfg->monitor, cfg->monitor_count) != ESP_OK) {
            return send_error(req, "503 Service Unavailable",
                              "config saved; failed to update monitor list");
        }
        sa818_apply();
    }

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddBoolToObject(r, "reboot_required", reboot);
    return send_json(req, r, NULL);
}

static esp_err_t h_password(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }
    if (!request_csrf(req)) {
        return send_error(req, "403 Forbidden", "missing X-OSVX-Request");
    }

    char body[512];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "400 Bad Request", "empty body");
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return send_error(req, "400 Bad Request", "bad json");
    }
    const cJSON *user = cJSON_GetObjectItemCaseSensitive(root, "user");
    const cJSON *pass = cJSON_GetObjectItemCaseSensitive(root, "pass");
    bool ok = cJSON_IsString(pass) && strlen(pass->valuestring) >= 6;
    if (ok) {
        ok = settings_web_set_password(cJSON_IsString(user) ? user->valuestring : NULL,
                                       pass->valuestring) == ESP_OK;
    }
    cJSON_Delete(root);
    if (!ok) {
        return send_error(req, "400 Bad Request", "password too short");
    }

    session_clear_all();
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r, NULL);
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }
    if (!request_csrf(req)) {
        return send_error(req, "403 Forbidden", "missing X-OSVX-Request");
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    send_json(req, r, NULL);
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 3, NULL);
    return ESP_OK;
}

static esp_err_t h_ota(httpd_req_t *req)
{
    if (!request_auth(req)) {
        return send_error(req, "401 Unauthorized", "login required");
    }
    if (!request_csrf(req)) {
        return send_error(req, "403 Forbidden", "missing X-OSVX-Request");
    }
    if (ota_is_active()) {
        return send_error(req, "409 Conflict", "update already in progress");
    }

    static uint8_t buf[OTA_CHUNK];
    size_t total = 0;
    esp_err_t err = ESP_OK;

    while (req->content_len == 0 || total < req->content_len) {
        int n = httpd_req_recv(req, (char *)buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        err = ota_write(buf, (size_t)n);
        if (err != ESP_OK) {
            break;
        }
        total += (size_t)n;
        if ((total & 0xFFFF) < (size_t)n) {
            ESP_LOGI(TAG, "OTA: %u KiB received", (unsigned)(total / 1024));
        }
    }

    if (err != ESP_OK) {
        ota_abort();
        return send_error(req, "400 Bad Request", esp_err_to_name(err));
    }
    if (total == 0) {
        ota_abort();
        return send_error(req, "400 Bad Request", "empty image");
    }

    ESP_LOGI(TAG, "OTA: %u bytes received, finalizing", (unsigned)total);
    err = ota_finish();
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", esp_err_to_name(err));
    }

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddBoolToObject(r, "reboot", true);
    send_json(req, r, NULL);

    /* Give the response time to leave the socket before restarting. */
    xTaskCreate(reboot_task, "ota_reboot", 2048, NULL, 3, NULL);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Server                                                              */
/* ------------------------------------------------------------------ */

static const httpd_uri_t s_uris[] = {
    { .uri = "/",             .method = HTTP_GET,  .handler = h_index },
    { .uri = "/index.html",   .method = HTTP_GET,  .handler = h_index },
    { .uri = "/app.js",       .method = HTTP_GET,  .handler = h_appjs },
    { .uri = "/style.css",    .method = HTTP_GET,  .handler = h_style },
    { .uri = "/api/login",    .method = HTTP_POST, .handler = h_login },
    { .uri = "/api/logout",   .method = HTTP_POST, .handler = h_logout },
    { .uri = "/api/status",   .method = HTTP_GET,  .handler = h_status },
    { .uri = "/api/config",   .method = HTTP_GET,  .handler = h_config_get },
    { .uri = "/api/config",   .method = HTTP_POST, .handler = h_config_post },
    { .uri = "/api/password", .method = HTTP_POST, .handler = h_password },
    { .uri = "/api/reboot",   .method = HTTP_POST, .handler = h_reboot },
    { .uri = "/api/ota",      .method = HTTP_POST, .handler = h_ota },
};

esp_err_t web_server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = sizeof(s_uris) / sizeof(s_uris[0]) + 2;
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 15;
    cfg.send_wait_timeout = 15;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start: %s", esp_err_to_name(err));
        return err;
    }
    for (size_t i = 0; i < sizeof(s_uris) / sizeof(s_uris[0]); i++) {
        httpd_register_uri_handler(s_server, &s_uris[i]);
    }
    ESP_LOGI(TAG, "web UI on port %d", cfg.server_port);
    return ESP_OK;
}

void web_server_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}
