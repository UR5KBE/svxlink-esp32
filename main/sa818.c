/*
 * OpenSVX - SA818 / SA868 transceiver driver
 *
 * The module is controlled with AT commands over UART at 9600 8N1:
 *   AT+DMOCONNECT
 *   AT+DMOSETGROUP=<bw>,<tx>,<rx>,<tx_tone>,<squelch>,<rx_tone>
 *   AT+DMOSETVOLUME=<1..8>
 *   AT+SETFILTER=<pre>,<high>,<low>
 * Frequencies are sent in MHz with four decimals; CTCSS is a four digit
 * index ("0000" = none), as documented in the SA818 programming manual.
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "opensvx.h"
#include "sa818.h"
#include "settings.h"

static const char *TAG = OSVX_TAG;

#define SA818_UART      UART_NUM_1
#define SA818_BAUD      9600
#define SA818_RX_BUF    2048

static const char *const k_ctcss[] = {
    "0000", "0001", "0002", "0003", "0004", "0005", "0006", "0007", "0008",
    "0009", "0010", "0011", "0012", "0013", "0014", "0015", "0016", "0017",
    "0018", "0019", "0020", "0021", "0022", "0023", "0024", "0025", "0026",
    "0027", "0028", "0029", "0030", "0031", "0032", "0033", "0034", "0035",
    "0036", "0037", "0038",
};
#define CTCSS_COUNT ((int)(sizeof(k_ctcss) / sizeof(k_ctcss[0])))

static SemaphoreHandle_t s_lock;
static bool s_present;
static const osvx_board_t *s_board;

static esp_err_t read_response(char *resp, size_t len, int timeout_ms)
{
    size_t used = 0;
    int waited = 0;
    uint8_t ch;

    if (len > 0) {
        resp[0] = '\0';
    }

    while (waited < timeout_ms && used + 1 < len) {
        int n = uart_read_bytes(SA818_UART, &ch, 1, pdMS_TO_TICKS(20));
        waited += 20;
        if (n <= 0) {
            if (used > 0 && resp[used - 1] == '\n') {
                break;
            }
            continue;
        }
        resp[used++] = (char)ch;
        resp[used] = '\0';
        if (ch == '\n') {
            break;
        }
    }

    /* Trim CR/LF */
    while (used > 0 && (resp[used - 1] == '\r' || resp[used - 1] == '\n')) {
        resp[--used] = '\0';
    }
    return used > 0 ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t sa818_command(const char *cmd, char *resp, size_t len, int timeout_ms)
{
    if (resp != NULL && len > 0) {
        resp[0] = '\0';
    }
    if (cmd == NULL || resp == NULL || len == 0 || timeout_ms <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    char line[128];
    int line_len = snprintf(line, sizeof(line), "%s\r\n", cmd);
    if (line_len < 0 || (size_t)line_len >= sizeof(line)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(timeout_ms + 500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    uart_flush_input(SA818_UART);
    int written = uart_write_bytes(SA818_UART, line, (size_t)line_len);
    esp_err_t err = written == line_len
        ? uart_wait_tx_done(SA818_UART, pdMS_TO_TICKS(timeout_ms))
        : ESP_FAIL;

    if (err == ESP_OK) {
        err = read_response(resp, len, timeout_ms);
    }
    xSemaphoreGive(s_lock);

    if (err == ESP_OK) {
        ESP_LOGD(TAG, "SA818 %s -> %s", cmd, resp);
    } else {
        ESP_LOGW(TAG, "SA818 %s -> no response", cmd);
    }
    return err;
}

static bool response_ok(const char *resp)
{
    const char *colon = strrchr(resp, ':');
    return colon != NULL && colon[1] == '0';
}

esp_err_t sa818_init(const osvx_board_t *board)
{
    if (board == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (board->trx_tx < 0 || board->trx_rx < 0 ||
        !GPIO_IS_VALID_OUTPUT_GPIO(board->trx_tx) ||
        !GPIO_IS_VALID_GPIO(board->trx_rx) ||
        (board->trx_pd >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(board->trx_pd)) ||
        (board->trx_hl >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(board->trx_hl))) {
        ESP_LOGE(TAG, "Invalid SA818 UART or control GPIO configuration");
        return ESP_ERR_INVALID_ARG;
    }
    s_board = board;
    s_present = false;

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Power up the module, then select the board's high-power logic level. */
    if (board->trx_pd >= 0) {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << board->trx_pd,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t err = gpio_config(&io);
        if (err != ESP_OK) return err;
        err = gpio_set_level((gpio_num_t)board->trx_pd, 1);
        if (err != ESP_OK) return err;
        vTaskDelay(pdMS_TO_TICKS(800));
    }
    if (board->trx_hl >= 0) {
        esp_err_t err = sa818_set_hl(true);
        if (err != ESP_OK) return err;
    }

    const uart_config_t uart_cfg = {
        .baud_rate = SA818_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(SA818_UART, SA818_RX_BUF, 0, 0, NULL, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "UART install failed: %s", esp_err_to_name(err));
        return err;
    }
    err = uart_param_config(SA818_UART, &uart_cfg);
    if (err != ESP_OK) return err;
    err = uart_set_pin(SA818_UART, board->trx_tx, board->trx_rx,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;

    char resp[96];
    for (int attempt = 0; attempt < 5; attempt++) {
        err = sa818_command("AT+DMOCONNECT", resp, sizeof(resp), 800);
        if (err == ESP_OK && response_ok(resp)) {
            s_present = true;
            ESP_LOGI(TAG, "SA818/SA868 detected (%s)", resp);
            break;
        }
        if (attempt < 4) {
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
    if (!s_present) {
        ESP_LOGW(TAG, "SA818/SA868 not responding on GPIO%d/%d",
                 board->trx_tx, board->trx_rx);
    }
    return ESP_OK;
}

esp_err_t sa818_set_hl(bool high)
{
    if (s_board == NULL || s_board->trx_hl < 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << s_board->trx_hl,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;
    bool high_power_level = s_board->trx_hl_high_power_level;
    return gpio_set_level((gpio_num_t)s_board->trx_hl,
                          high == high_power_level ? 1 : 0);
}

esp_err_t sa818_set_group(int rx_hz, int tx_hz, int bw, int squelch,
                          int ctcss_tx, int ctcss_rx)
{
    if (rx_hz <= 0 || tx_hz <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ctcss_tx < 0 || ctcss_tx >= CTCSS_COUNT) {
        ctcss_tx = 0;
    }
    if (ctcss_rx < 0 || ctcss_rx >= CTCSS_COUNT) {
        ctcss_rx = 0;
    }
    squelch = squelch < 0 ? 0 : (squelch > 8 ? 8 : squelch);

    char cmd[96];
    snprintf(cmd, sizeof(cmd), "AT+DMOSETGROUP=%d,%.4f,%.4f,%s,%d,%s",
             bw ? 1 : 0, tx_hz / 1000000.0, rx_hz / 1000000.0,
             k_ctcss[ctcss_tx], squelch, k_ctcss[ctcss_rx]);

    char resp[96] = {0};
    esp_err_t err = sa818_command(cmd, resp, sizeof(resp), 1500);
    if (err != ESP_OK || !response_ok(resp)) {
        ESP_LOGE(TAG, "set group failed: %s", resp);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "SA818 RX %.4f MHz TX %.4f MHz bw=%s sq=%d",
             rx_hz / 1000000.0, tx_hz / 1000000.0,
             bw ? "25k" : "12.5k", squelch);
    return ESP_OK;
}

esp_err_t sa818_set_volume(int level)
{
    level = level < 1 ? 1 : (level > 8 ? 8 : level);
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+DMOSETVOLUME=%d", level);
    char resp[96];
    esp_err_t err = sa818_command(cmd, resp, sizeof(resp), 500);
    return (err == ESP_OK && response_ok(resp)) ? ESP_OK : ESP_FAIL;
}

esp_err_t sa818_apply(void)
{
    if (!s_present) {
        ESP_LOGW(TAG, "SA818 configuration skipped: module is not responding");
        return ESP_ERR_INVALID_STATE;
    }
    const osvx_config_t *cfg = settings_get();

    if (cfg->trx_rx_hz <= 0 || cfg->trx_tx_hz <= 0) {
        ESP_LOGI(TAG, "SA818 frequencies not configured");
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = sa818_set_group(cfg->trx_rx_hz, cfg->trx_tx_hz,
                                    cfg->trx_bw, cfg->trx_squelch,
                                    cfg->trx_ctcss_tx, cfg->trx_ctcss_rx);
    if (err != ESP_OK) {
        return err;
    }
    err = sa818_set_volume(cfg->volume / 12 + 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SA818 volume configuration failed");
        return err;
    }
    char resp[96];
    err = sa818_command("AT+SETFILTER=1,1,1", resp, sizeof(resp), 500);
    if (err != ESP_OK || !response_ok(resp)) {
        ESP_LOGE(TAG, "SA818 filter configuration failed: %s",
                 err == ESP_OK ? resp : esp_err_to_name(err));
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool sa818_present(void)
{
    return s_present;
}
