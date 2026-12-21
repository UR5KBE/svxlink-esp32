/*
 * OpenSVX - PTT / squelch / LEDs
 */
#include <stdbool.h>
#include <stdatomic.h>

#include "driver/gpio.h"
#include "esp_log.h"

#include "opensvx.h"
#include "ptt.h"

static const char *TAG = OSVX_TAG;

static const osvx_board_t *s_board;
static atomic_bool s_tx;
static bool s_rx_led;
static bool s_tx_led;

static void out_level(int pin, bool active, bool active_high)
{
    if (pin < 0) {
        return;
    }
    gpio_set_level((gpio_num_t)pin, (active == active_high) ? 1 : 0);
}

esp_err_t ptt_init(const osvx_board_t *board)
{
    if (board == NULL ||
        (board->ptt >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(board->ptt)) ||
        (board->rx_led >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(board->rx_led)) ||
        (board->tx_led >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(board->tx_led)) ||
        (board->adc_bias_out >= 0 &&
         !GPIO_IS_VALID_OUTPUT_GPIO(board->adc_bias_out)) ||
        (board->sql >= 0 && !GPIO_IS_VALID_GPIO(board->sql)) ||
        (board->phys_ptt1 >= 0 && !GPIO_IS_VALID_GPIO(board->phys_ptt1)) ||
        (board->phys_ptt2 >= 0 && !GPIO_IS_VALID_GPIO(board->phys_ptt2))) {
        ESP_LOGE(TAG, "Invalid PTT/SQL GPIO configuration");
        return ESP_ERR_INVALID_ARG;
    }
    int outputs[] = { board->ptt, board->rx_led, board->tx_led };
    int inputs[] = { board->sql, board->phys_ptt1, board->phys_ptt2 };
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
        for (size_t j = 0; j < sizeof(inputs) / sizeof(inputs[0]); j++) {
            if (outputs[i] >= 0 && outputs[i] == inputs[j]) {
                ESP_LOGE(TAG, "GPIO%d assigned as both input and output", outputs[i]);
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    if (board->ptt >= 0 &&
        (board->ptt == board->rx_led || board->ptt == board->tx_led)) {
        ESP_LOGE(TAG, "PTT GPIO cannot be shared with an LED");
        return ESP_ERR_INVALID_ARG;
    }
    if (board->dac_out >= 0 && board->dac_out == board->adc_bias_out) {
        ESP_LOGE(TAG, "DAC audio and ADC bias cannot share a GPIO");
        return ESP_ERR_INVALID_ARG;
    }
    int peripherals[] = {
        board->trx_tx, board->trx_rx, board->trx_hl, board->trx_pd,
        board->dac_out, board->adc_in, board->i2s_bck, board->i2s_ws,
        board->i2s_dout, board->i2s_din, board->i2s_mclk, board->adc_bias_out,
        board->i2c_sda, board->i2c_scl
    };
    for (size_t i = 0; i < sizeof(peripherals) / sizeof(peripherals[0]); i++) {
        if (peripherals[i] >= 0 &&
            (peripherals[i] == board->ptt || peripherals[i] == board->sql)) {
            ESP_LOGE(TAG, "PTT/SQL GPIO%d conflicts with a peripheral", peripherals[i]);
            return ESP_ERR_INVALID_ARG;
        }
    }
    s_board = board;
    if (board->ptt >= 0) {
        esp_err_t err = gpio_set_level((gpio_num_t)board->ptt,
                                        board->ptt_active_high ? 0 : 1);
        if (err != ESP_OK) return err;
    }

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    int outs[3] = { board->ptt, board->rx_led, board->tx_led };
    for (int i = 0; i < 3; i++) {
        if (outs[i] >= 0) {
            out.pin_bit_mask |= (1ULL << outs[i]);
        }
    }
    if (out.pin_bit_mask) {
        esp_err_t err = gpio_config(&out);
        if (err != ESP_OK) return err;
    }

    gpio_config_t in = {
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    int ins[4] = { board->sql, board->phys_ptt1, board->phys_ptt2, -1 };
    for (int i = 0; i < 4; i++) {
        if (ins[i] >= 0) {
            in.pin_bit_mask |= (1ULL << ins[i]);
        }
    }
    if (in.pin_bit_mask) {
        esp_err_t err = gpio_config(&in);
        if (err != ESP_OK) return err;
    }

    ptt_set(false);
    ptt_leds(false, false);

    ESP_LOGI(TAG, "PTT GPIO=%d SQL GPIO=%d RX_LED=%d TX_LED=%d",
             board->ptt, board->sql, board->rx_led, board->tx_led);
    return ESP_OK;
}

void ptt_set(bool tx)
{
    atomic_store(&s_tx, tx);
    if (s_board != NULL) {
        out_level(s_board->ptt, tx, s_board->ptt_active_high);
    }
}

bool ptt_get(void)
{
    return atomic_load(&s_tx);
}

bool ptt_sql_open(void)
{
    if (s_board == NULL || s_board->sql < 0) {
        return false;
    }
    bool level = gpio_get_level((gpio_num_t)s_board->sql) != 0;
    return s_board->sql_active_high ? level : !level;
}

void ptt_leds(bool rx_active, bool tx_active)
{
    if (s_board == NULL) {
        return;
    }
    if (rx_active == s_rx_led && tx_active == s_tx_led) {
        return;
    }
    s_rx_led = rx_active;
    s_tx_led = tx_active;
    if (s_board->rx_led == s_board->tx_led) {
        out_level(s_board->rx_led, rx_active || tx_active, s_board->led_active_high);
    } else {
        out_level(s_board->rx_led, rx_active, s_board->led_active_high);
        out_level(s_board->tx_led, tx_active, s_board->led_active_high);
    }
}

bool ptt_physical_pressed(void)
{
    if (s_board == NULL) {
        return false;
    }
    int pins[2] = { s_board->phys_ptt1, s_board->phys_ptt2 };
    for (int i = 0; i < 2; i++) {
        if (pins[i] >= 0 && gpio_get_level((gpio_num_t)pins[i]) == 0) {
            return true;
        }
    }
    return false;
}
