/*
 * OpenSVX - persistent configuration
 *
 * One JSON blob in NVS keeps the whole configuration. Secrets that must be
 * checked often (web password) use PBKDF2-HMAC-SHA256 with a random salt.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/version.h"

#include "opensvx.h"
#include "settings.h"

#define NVS_NS      "osvx"
#define NVS_KEY     "cfg"
#define AUTH_NS     "osvauth"
#define PBKDF2_ITER 10000
#define SALT_LEN    16
#define HASH_LEN    32

static const char *TAG = OSVX_TAG;

static osvx_config_t s_cfg;
static osvx_board_t  s_board;
static char          s_device_id[24];
static char          s_ap_ssid[33];
static char          s_ap_pass[65];
static char          s_web_user[16] = "admin";
static bool          s_web_default = true;

static const char *const k_gpio_names[OSVX_GPIO_COUNT] = {
    "ptt", "sql", "rx_led", "tx_led",
    "i2s_bck", "i2s_ws", "i2s_dout", "i2s_din", "i2s_mclk",
    "i2c_sda", "i2c_scl",
    "trx_tx", "trx_rx", "trx_hl", "trx_pd", "boot",
    "dac_out", "adc_in",
    "phys_ptt1", "phys_ptt2", "pixels",
    "hw_ver0", "hw_ver1",
};

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void str_copy(char *dst, size_t len, const char *src)
{
    if (len == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, len, "%s", src);
}

static void cfg_defaults(osvx_config_t *c)
{
    memset(c, 0, sizeof(*c));
    str_copy(c->board, sizeof(c->board), CONFIG_OSVX_DEFAULT_BOARD);
    c->port = 5300;
    c->tg = 0;
    c->volume = 70;
    c->dtmf_enable = false;
    c->ap_fallback = true;
    c->trx_bw = 0;
    c->trx_squelch = 1;
    c->trx_power = 8;
    c->disp_type = 0;
    c->disp_sck = -1;
    c->disp_mosi = -1;
    c->disp_dc = -1;
    c->disp_cs = -1;
    c->disp_rst = -1;
    c->disp_bl = -1;
    c->disp_w = 240;
    c->disp_h = 320;
    for (int i = 0; i < OSVX_GPIO_COUNT; i++) {
        c->gpio[i] = -1;
    }
}

static void resolve_board(void)
{
    const osvx_board_t *profile = osvx_board_by_name(s_cfg.board);
    osvx_board_resolve(profile, s_cfg.gpio, &s_board);

    if (strcmp(s_cfg.board, "auto") == 0) {
        /* Remember what we actually selected so the UI can show it. */
        str_copy(s_cfg.board, sizeof(s_cfg.board), profile->name);
    }
}

static void make_device_id(void)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_device_id, sizeof(s_device_id), "OSVX-%02X%02X%02X",
             mac[3], mac[4], mac[5]);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "OpenSVX-%02X%02X%02X",
             mac[3], mac[4], mac[5]);
}

static void ensure_ap_credentials(void)
{
    if (s_cfg.ap_ssid[0] == '\0') {
        str_copy(s_cfg.ap_ssid, sizeof(s_cfg.ap_ssid), "OpenSVX");
    }
    str_copy(s_cfg.ap_pass, sizeof(s_cfg.ap_pass), "OpenSvx1");
    str_copy(s_ap_ssid, sizeof(s_ap_ssid), s_cfg.ap_ssid);
    str_copy(s_ap_pass, sizeof(s_ap_pass), s_cfg.ap_pass);
}

static void gen_password(char *out, size_t len)
{
    static const char charset[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (size_t i = 0; i + 1 < len; i++) {
        out[i] = charset[esp_random() % (sizeof(charset) - 1)];
    }
    out[len - 1] = '\0';
}

static esp_err_t pbkdf2(const char *pass, const uint8_t *salt, size_t salt_len,
                        uint8_t *out, size_t out_len)
{
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                            (const unsigned char *)pass,
                                            strlen(pass), salt, salt_len,
                                            PBKDF2_ITER, out_len, out);
#else
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    int rc = md == NULL ? -1 :
             mbedtls_pkcs5_pbkdf2_hmac(md,
                                       (const unsigned char *)pass,
                                       strlen(pass), salt, salt_len,
                                       PBKDF2_ITER, out_len, out);
#endif
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

static void auth_store(nvs_handle_t h, const char *user, const char *pass,
                       bool mark_changed)
{
    uint8_t salt[SALT_LEN];
    uint8_t hash[HASH_LEN];

    for (int i = 0; i < SALT_LEN; i += 4) {
        uint32_t r = esp_random();
        memcpy(salt + i, &r, 4);
    }
    if (pbkdf2(pass, salt, sizeof(salt), hash, sizeof(hash)) != ESP_OK) {
        ESP_LOGE(TAG, "PBKDF2 failed");
        return;
    }
    nvs_set_str(h, "user", user);
    nvs_set_blob(h, "salt", salt, sizeof(salt));
    nvs_set_blob(h, "hash", hash, sizeof(hash));
    if (mark_changed) {
        uint8_t one = 1;
        nvs_set_blob(h, "changed", &one, 1);
    }
    nvs_commit(h);
    str_copy(s_web_user, sizeof(s_web_user), user);
    s_web_default = false;
}

static void auth_init(void)
{
    nvs_handle_t h;
    if (nvs_open(AUTH_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "cannot open auth NVS");
        return;
    }

    size_t len = sizeof(s_web_user);
    if (nvs_get_str(h, "user", s_web_user, &len) != ESP_OK) {
        str_copy(s_web_user, sizeof(s_web_user), "admin");
        nvs_set_str(h, "user", s_web_user);
    }

    uint8_t salt[SALT_LEN];
    uint8_t hash[HASH_LEN];
    size_t sl = sizeof(salt);
    size_t hl = sizeof(hash);
    bool have = nvs_get_blob(h, "salt", salt, &sl) == ESP_OK &&
                nvs_get_blob(h, "hash", hash, &hl) == ESP_OK;

    if (!have) {
        auth_store(h, "admin", "OpenSvx1", false);
        ESP_LOGW(TAG, "=================================================");
        ESP_LOGW(TAG, " OpenSVX first start");
        ESP_LOGW(TAG, " Web UI user: admin");
        ESP_LOGW(TAG, " Web UI pass: OpenSvx1");
        ESP_LOGW(TAG, " Change it after the first login.");
        ESP_LOGW(TAG, "=================================================");
    }

    uint8_t changed = 0;
    size_t cl = sizeof(changed);
    s_web_default = nvs_get_blob(h, "changed", &changed, &cl) != ESP_OK || changed == 0;
    nvs_close(h);
}

/* ------------------------------------------------------------------ */
/* JSON                                                                */
/* ------------------------------------------------------------------ */

static void j_str(cJSON *o, const char *k, const char *v, bool include)
{
    if (include) {
        cJSON_AddStringToObject(o, k, v != NULL ? v : "");
    }
}

static cJSON *cfg_to_json(const osvx_config_t *c, bool include_secrets)
{
    cJSON *r = cJSON_CreateObject();

    cJSON_AddNumberToObject(r, "schema", 2);
    cJSON_AddStringToObject(r, "board", c->board);
    cJSON_AddStringToObject(r, "callsign", c->callsign);
    j_str(r, "auth_key", c->auth_key, include_secrets);
    cJSON_AddStringToObject(r, "server", c->server);
    cJSON_AddNumberToObject(r, "port", c->port);
    cJSON_AddNumberToObject(r, "tg", c->tg);

    cJSON *mon = cJSON_AddArrayToObject(r, "monitor");
    for (int i = 0; i < c->monitor_count; i++) {
        cJSON_AddItemToArray(mon, cJSON_CreateNumber(c->monitor[i]));
    }

    cJSON *wifi = cJSON_AddObjectToObject(r, "wifi");
    cJSON_AddStringToObject(wifi, "ssid", c->wifi_ssid);
    j_str(wifi, "pass", c->wifi_pass, include_secrets);
    cJSON_AddBoolToObject(wifi, "pass_set", c->wifi_pass[0] != '\0');
    cJSON_AddBoolToObject(wifi, "open", c->wifi_pass[0] == '\0');

    cJSON *ap = cJSON_AddObjectToObject(r, "ap");
    cJSON_AddStringToObject(ap, "ssid", c->ap_ssid);
    cJSON_AddStringToObject(ap, "pass", c->ap_pass);
    cJSON_AddBoolToObject(ap, "fallback", c->ap_fallback);

    cJSON *node = cJSON_AddObjectToObject(r, "node");
    cJSON_AddStringToObject(node, "name", c->node_name);
    cJSON_AddStringToObject(node, "qth", c->qth);

    cJSON_AddNumberToObject(r, "volume", c->volume);
    cJSON_AddBoolToObject(r, "dtmf_enable", c->dtmf_enable);
    cJSON_AddBoolToObject(r, "ptt_serial", c->ptt_serial);

    cJSON *gpio = cJSON_AddObjectToObject(r, "gpio");
    for (int i = 0; i < OSVX_GPIO_COUNT; i++) {
        cJSON_AddNumberToObject(gpio, k_gpio_names[i], c->gpio[i]);
    }

    cJSON *trx = cJSON_AddObjectToObject(r, "trx");
    cJSON_AddNumberToObject(trx, "rx_hz", c->trx_rx_hz);
    cJSON_AddNumberToObject(trx, "tx_hz", c->trx_tx_hz);
    cJSON_AddNumberToObject(trx, "bw", c->trx_bw);
    cJSON_AddNumberToObject(trx, "squelch", c->trx_squelch);
    cJSON_AddNumberToObject(trx, "ctcss_tx", c->trx_ctcss_tx);
    cJSON_AddNumberToObject(trx, "ctcss_rx", c->trx_ctcss_rx);
    cJSON_AddNumberToObject(trx, "power", c->trx_power);

    cJSON *disp = cJSON_AddObjectToObject(r, "display");
    cJSON_AddNumberToObject(disp, "type", c->disp_type);
    cJSON_AddNumberToObject(disp, "sck", c->disp_sck);
    cJSON_AddNumberToObject(disp, "mosi", c->disp_mosi);
    cJSON_AddNumberToObject(disp, "dc", c->disp_dc);
    cJSON_AddNumberToObject(disp, "cs", c->disp_cs);
    cJSON_AddNumberToObject(disp, "rst", c->disp_rst);
    cJSON_AddNumberToObject(disp, "bl", c->disp_bl);
    cJSON_AddNumberToObject(disp, "width", c->disp_w);
    cJSON_AddNumberToObject(disp, "height", c->disp_h);

    return r;
}

static bool j_string(const cJSON *o, const char *k, char *dst, size_t len)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsString(i) || i->valuestring == NULL) {
        return false;
    }
    snprintf(dst, len, "%s", i->valuestring);
    return true;
}

static bool j_int(const cJSON *o, const char *k, int *dst)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(i)) {
        return false;
    }
    *dst = i->valueint;
    return true;
}

static bool j_bool(const cJSON *o, const char *k, bool *dst)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsBool(i)) {
        *dst = cJSON_IsTrue(i);
        return true;
    }
    if (cJSON_IsNumber(i)) {
        *dst = i->valueint != 0;
        return true;
    }
    return false;
}

static bool gpio_pin_valid(int pin)
{
    return (pin >= 0 && pin <= 5) ||
           (pin >= 12 && pin <= 19) ||
           (pin >= 21 && pin <= 23) ||
           (pin >= 25 && pin <= 27) ||
           (pin >= 32 && pin <= 39);
}

static void cfg_parse(osvx_config_t *c, const cJSON *root)
{
    const cJSON *o;

    j_string(root, "board", c->board, sizeof(c->board));
    j_string(root, "callsign", c->callsign, sizeof(c->callsign));
    j_string(root, "auth_key", c->auth_key, sizeof(c->auth_key));
    j_string(root, "server", c->server, sizeof(c->server));

    int v;
    if (j_int(root, "port", &v) && v > 0 && v < 65536) c->port = (uint16_t)v;
    if (j_int(root, "tg", &v) && v >= 0) c->tg = (uint32_t)v;

    o = cJSON_GetObjectItemCaseSensitive(root, "monitor");
    if (cJSON_IsArray(o)) {
        c->monitor_count = 0;
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, o) {
            if (cJSON_IsNumber(it) && c->monitor_count < OSVX_MAX_MONITOR) {
                c->monitor[c->monitor_count++] = (uint32_t)it->valuedouble;
            }
        }
    }

    o = cJSON_GetObjectItemCaseSensitive(root, "wifi");
    if (cJSON_IsObject(o)) {
        j_string(o, "ssid", c->wifi_ssid, sizeof(c->wifi_ssid));
        char pass[65];
        bool open = false;
        j_bool(o, "open", &open);
        if (open) {
            c->wifi_pass[0] = '\0';
        } else if (j_string(o, "pass", pass, sizeof(pass)) && pass[0] != '\0') {
            str_copy(c->wifi_pass, sizeof(c->wifi_pass), pass);
        }
    }

    o = cJSON_GetObjectItemCaseSensitive(root, "ap");
    if (cJSON_IsObject(o)) {
        j_string(o, "ssid", c->ap_ssid, sizeof(c->ap_ssid));
        char pass[65];
        if (j_string(o, "pass", pass, sizeof(pass)) && strlen(pass) >= 8) {
            str_copy(c->ap_pass, sizeof(c->ap_pass), pass);
        }
        j_bool(o, "fallback", &c->ap_fallback);
    }

    o = cJSON_GetObjectItemCaseSensitive(root, "node");
    if (cJSON_IsObject(o)) {
        j_string(o, "name", c->node_name, sizeof(c->node_name));
        j_string(o, "qth", c->qth, sizeof(c->qth));
    }

    if (j_int(root, "volume", &v)) c->volume = v < 0 ? 0 : (v > 100 ? 100 : v);
    j_bool(root, "dtmf_enable", &c->dtmf_enable);
    j_bool(root, "ptt_serial", &c->ptt_serial);

    o = cJSON_GetObjectItemCaseSensitive(root, "gpio");
    if (cJSON_IsObject(o)) {
        for (int i = 0; i < OSVX_GPIO_COUNT; i++) {
            if (j_int(o, k_gpio_names[i], &v)) {
                c->gpio[i] = gpio_pin_valid(v) ? v : -1;
            }
        }
    }

    o = cJSON_GetObjectItemCaseSensitive(root, "trx");
    if (cJSON_IsObject(o)) {
        if (j_int(o, "rx_hz", &v)) c->trx_rx_hz = v;
        if (j_int(o, "tx_hz", &v)) c->trx_tx_hz = v;
        if (j_int(o, "bw", &v)) c->trx_bw = v ? 1 : 0;
        if (j_int(o, "squelch", &v)) c->trx_squelch = v < 0 ? 0 : (v > 8 ? 8 : v);
        if (j_int(o, "ctcss_tx", &v)) c->trx_ctcss_tx = v;
        if (j_int(o, "ctcss_rx", &v)) c->trx_ctcss_rx = v;
        if (j_int(o, "power", &v)) c->trx_power = v < 1 ? 1 : (v > 8 ? 8 : v);
    }

    o = cJSON_GetObjectItemCaseSensitive(root, "display");
    if (cJSON_IsObject(o)) {
        if (j_int(o, "type", &v)) c->disp_type = v;
        if (j_int(o, "sck", &v)) c->disp_sck = v;
        if (j_int(o, "mosi", &v)) c->disp_mosi = v;
        if (j_int(o, "dc", &v)) c->disp_dc = v;
        if (j_int(o, "cs", &v)) c->disp_cs = v;
        if (j_int(o, "rst", &v)) c->disp_rst = v;
        if (j_int(o, "bl", &v)) c->disp_bl = v;
        if (j_int(o, "width", &v)) c->disp_w = v;
        if (j_int(o, "height", &v)) c->disp_h = v;
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t settings_load(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }

    size_t len = 0;
    err = nvs_get_blob(h, NVS_KEY, NULL, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND || len == 0) {
        cfg_defaults(&s_cfg);
        nvs_close(h);
        resolve_board();
        ensure_ap_credentials();
        settings_save();
        return ESP_OK;
    }
    if (err != ESP_OK) {
        nvs_close(h);
        return err;
    }

    char *buf = malloc(len + 1);
    if (buf == NULL) {
        nvs_close(h);
        return ESP_ERR_NO_MEM;
    }
    err = nvs_get_blob(h, NVS_KEY, buf, &len);
    nvs_close(h);
    if (err != ESP_OK) {
        free(buf);
        return err;
    }
    buf[len] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (root == NULL) {
        ESP_LOGE(TAG, "config JSON is corrupt, using defaults");
        cfg_defaults(&s_cfg);
        resolve_board();
        ensure_ap_credentials();
        return settings_save();
    }

    cfg_defaults(&s_cfg);
    cfg_parse(&s_cfg, root);
    int schema = 0;
    bool migrate_dtmf = !j_int(root, "schema", &schema) || schema < 2;
    if (migrate_dtmf) {
        s_cfg.dtmf_enable = false;
        ESP_LOGW(TAG, "DTMF control disabled during config migration; enable it explicitly if needed");
    }
    cJSON_Delete(root);

    resolve_board();
    ensure_ap_credentials();
    return migrate_dtmf ? settings_save() : ESP_OK;
}

esp_err_t settings_save(void)
{
    cJSON *root = cfg_to_json(&s_cfg, true);
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == NULL) {
        return ESP_ERR_NO_MEM;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, NVS_KEY, text, strlen(text));
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    cJSON_free(text);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot save config: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t settings_reload(void)
{
    return settings_load();
}

void settings_factory_reset(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    /* A factory reset must also restore the first-boot web credentials,
     * otherwise a forgotten password cannot be recovered from the console. */
    if (nvs_open(AUTH_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

esp_err_t settings_init(void)
{
    make_device_id();

    esp_err_t err = settings_load();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings load failed: %s", esp_err_to_name(err));
        cfg_defaults(&s_cfg);
        resolve_board();
        ensure_ap_credentials();
        settings_save();
    }
    auth_init();

    ESP_LOGI(TAG, "board=%s variant=%s dev=%s", s_board.name, s_board.variant,
             s_device_id);
    return ESP_OK;
}

const osvx_config_t *settings_get(void)
{
    return &s_cfg;
}

osvx_config_t *settings_mut(void)
{
    return &s_cfg;
}

const osvx_board_t *settings_board(void)
{
    return &s_board;
}

const osvx_board_t *settings_profile(void)
{
    return osvx_board_by_name(s_cfg.board);
}

const char *settings_device_id(void)
{
    return s_device_id;
}

const char *settings_ap_ssid(void)
{
    return s_ap_ssid;
}

const char *settings_ap_password(void)
{
    return s_ap_pass;
}

const char *settings_web_user(void)
{
    return s_web_user;
}

bool settings_web_check(const char *user, const char *pass)
{
    if (user == NULL || pass == NULL) {
        return false;
    }
    if (strcmp(user, s_web_user) != 0) {
        return false;
    }

    nvs_handle_t h;
    if (nvs_open(AUTH_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    uint8_t salt[SALT_LEN];
    uint8_t hash[HASH_LEN];
    uint8_t calc[HASH_LEN];
    size_t sl = sizeof(salt);
    size_t hl = sizeof(hash);
    bool ok = nvs_get_blob(h, "salt", salt, &sl) == ESP_OK &&
              nvs_get_blob(h, "hash", hash, &hl) == ESP_OK;
    nvs_close(h);
    if (!ok || pbkdf2(pass, salt, sl, calc, sizeof(calc)) != ESP_OK) {
        return false;
    }

    uint8_t diff = 0;
    for (size_t i = 0; i < sizeof(hash); i++) {
        diff |= hash[i] ^ calc[i];
    }
    return diff == 0;
}

esp_err_t settings_web_set_password(const char *user, const char *pass)
{
    if (pass == NULL || strlen(pass) < 6) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    if (nvs_open(AUTH_NS, NVS_READWRITE, &h) != ESP_OK) {
        return ESP_FAIL;
    }
    auth_store(h, user != NULL && user[0] ? user : "admin", pass, true);
    nvs_close(h);
    return ESP_OK;
}

bool settings_web_is_default(void)
{
    return s_web_default;
}

void settings_to_json(cJSON *root, bool include_secrets)
{
    cJSON *cfg = cfg_to_json(&s_cfg, include_secrets);
    if (cfg == NULL) {
        return;
    }
    cJSON_AddItemToObject(root, "config", cfg);
    cJSON_AddStringToObject(root, "device_id", s_device_id);
    cJSON_AddStringToObject(root, "board_variant", s_board.variant);
    cJSON_AddStringToObject(root, "firmware", OSVX_VERSION);
}

esp_err_t settings_from_json(const cJSON *root)
{
    if (!cJSON_IsObject(root)) {
        return ESP_ERR_INVALID_ARG;
    }
    const cJSON *cfg = cJSON_GetObjectItemCaseSensitive(root, "config");
    if (cJSON_IsObject(cfg)) {
        root = cfg;
    } else {
        /* Allow posting the config object directly. */
        cfg = root;
    }

    osvx_config_t next = s_cfg;
    cfg_parse(&next, cfg);
    s_cfg = next;
    ensure_ap_credentials();
    return settings_save();
}
