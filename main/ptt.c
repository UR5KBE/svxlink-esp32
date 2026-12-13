/*
 * OpenSVX - PTT / squelch / LEDs
 */
#include <stdbool.h>

#include "driver/gpio.h"
#include "esp_log.h"

#include "opensvx.h"
#include "ptt.h"

static const char *TAG = OSVX_TAG;

static const osvx_board_t *s_board;
static bool s_tx;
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
    s_board = board;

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
        gpio_config(&out);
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
        gpio_config(&in);
    }

    ptt_set(false);
    ptt_leds(false, false);

    ESP_LOGI(TAG, "PTT GPIO=%d SQL GPIO=%d RX_LED=%d TX_LED=%d",
             board->ptt, board->sql, board->rx_led, board->tx_led);
    return ESP_OK;
}

void ptt_set(bool tx)
{
    s_tx = tx;
    if (s_board != NULL) {
        out_level(s_board->ptt, tx, s_board->ptt_active_high);
        out_level(s_board->tx_led, tx, s_board->led_active_high);
        if (tx) {
            out_level(s_board->rx_led, false, s_board->led_active_high);
        }
    }
}

bool ptt_get(void)
{
    return s_tx;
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
    out_level(s_board->rx_led, rx_active, s_board->led_active_high);
    out_level(s_board->tx_led, tx_active, s_board->led_active_high);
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
