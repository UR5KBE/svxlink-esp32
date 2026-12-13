/*
 * OpenSVX - OTA update
 *
 * The uploaded image must be a regular ESP-IDF application image whose
 * project name is "opensvx". The update is written to the inactive OTA
 * partition and the bootloader rolls back if the new image does not start.
 */
#include <string.h>

#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "opensvx.h"
#include "ota.h"
#include "settings.h"

static const char *TAG = OSVX_TAG;

#define APP_DESC_OFFSET 0x20
#define PROJECT_OFFSET  0x50
#define HEADER_NEED     (PROJECT_OFFSET + 32)

static esp_ota_handle_t s_handle;
static const esp_partition_t *s_part;
static bool s_started;
static bool s_active;
static uint8_t s_header[HEADER_NEED];
static size_t s_header_len;

static void confirm_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20000));
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "OTA image confirmed (%s)", esp_err_to_name(err));
    vTaskDelete(NULL);
}

esp_err_t ota_init(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "new image pending verification");
        xTaskCreate(confirm_task, "ota_confirm", 3072, NULL, 3, NULL);
    }
    return ESP_OK;
}

static esp_err_t validate_header(void)
{
    if (s_header[0] != 0xE9) {
        ESP_LOGE(TAG, "not an ESP32 image (magic 0x%02X)", s_header[0]);
        return ESP_ERR_INVALID_ARG;
    }
    char project[33];
    memcpy(project, s_header + PROJECT_OFFSET, 32);
    project[32] = '\0';
    if (strncmp(project, OSVX_PROJECT_NAME, 32) != 0) {
        ESP_LOGE(TAG, "wrong project \"%s\" (expected %s)", project,
                 OSVX_PROJECT_NAME);
        return ESP_ERR_INVALID_ARG;
    }
    char version[33];
    memcpy(version, s_header + APP_DESC_OFFSET + 16, 32);
    version[32] = '\0';
    ESP_LOGI(TAG, "OTA image project=%s version=%s", project, version);
    return ESP_OK;
}

esp_err_t ota_begin(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_part = esp_ota_get_next_update_partition(NULL);
    if (s_part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (s_part->size < 0x10000) {
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t err = esp_ota_begin(s_part, OTA_WITH_SEQUENTIAL_WRITES, &s_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin: %s", esp_err_to_name(err));
        return err;
    }
    s_started = true;
    s_active = true;
    s_header_len = 0;
    return ESP_OK;
}

esp_err_t ota_write(const void *data, size_t len)
{
    if (data == NULL || len == 0) {
        return ESP_OK;
    }

    if (!s_started) {
        size_t need = HEADER_NEED - s_header_len;
        size_t take = len < need ? len : need;
        memcpy(s_header + s_header_len, data, take);
        s_header_len += take;
        data = (const uint8_t *)data + take;
        len -= take;

        if (s_header_len < HEADER_NEED) {
            return ESP_OK;
        }
        esp_err_t err = validate_header();
        if (err != ESP_OK) {
            s_active = false;
            return err;
        }
        err = ota_begin();
        if (err != ESP_OK) {
            return err;
        }
        /* The header is part of the image, so write it too. */
        err = esp_ota_write(s_handle, s_header, sizeof(s_header));
        if (err != ESP_OK) {
            ota_abort();
            return err;
        }
    }

    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t err = esp_ota_write(s_handle, data, len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_write: %s", esp_err_to_name(err));
        ota_abort();
    }
    return err;
}

esp_err_t ota_finish(void)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_ota_end(s_handle);
    s_started = false;
    s_active = false;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ota_set_boot_partition(s_part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set boot: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "OTA complete, boot partition set");
    return ESP_OK;
}

void ota_abort(void)
{
    if (s_started) {
        esp_ota_abort(s_handle);
        s_started = false;
    }
    s_active = false;
}

bool ota_is_active(void)
{
    return s_active;
}
