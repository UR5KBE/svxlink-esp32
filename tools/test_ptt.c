#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "opensvx.h"
#include "ptt.h"

static int levels[40];
static int modes[40];

esp_err_t gpio_set_level(gpio_num_t gpio, uint32_t level)
{
    assert(GPIO_IS_VALID_GPIO(gpio));
    levels[gpio] = (int)level;
    return ESP_OK;
}

int gpio_get_level(gpio_num_t gpio)
{
    assert(GPIO_IS_VALID_GPIO(gpio));
    return levels[gpio];
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    for (int gpio = 0; gpio < 40; gpio++) {
        if (config->pin_bit_mask & (UINT64_C(1) << gpio)) {
            modes[gpio] = config->mode;
        }
    }
    return ESP_OK;
}

int main(void)
{
    const osvx_board_t *board = osvx_board_by_name("kv4p_v1");
    assert(board->ptt == 18 && board->sql == 32 && !board->ptt_active_high);
    assert(board->trx_tx == 17 && board->trx_rx == 16 && board->trx_pd == 19);
    assert(board->dac_out == 25 && board->adc_in == 34);
    assert(board->adc_bias_out == 26 && board->adc_bias_mv == 1750);
    assert(ptt_init(board) == ESP_OK);
    assert(modes[18] == GPIO_MODE_OUTPUT && levels[18] == 1);
    assert(modes[32] == GPIO_MODE_INPUT);
    levels[32] = 1;
    assert(!ptt_sql_open());
    levels[32] = 0;
    assert(ptt_sql_open());
    assert(levels[18] == 1);
    ptt_set(true);
    assert(levels[18] == 0 && ptt_get());
    ptt_set(false);
    assert(levels[18] == 1 && !ptt_get());

    ptt_leds(true, false);
    assert(levels[2] == 1);
    ptt_leds(false, false);
    assert(levels[2] == 0);

    osvx_board_t invalid = *board;
    invalid.ptt = 34;
    assert(ptt_init(&invalid) == ESP_ERR_INVALID_ARG);
    invalid = *board;
    invalid.ptt = invalid.sql;
    assert(ptt_init(&invalid) == ESP_ERR_INVALID_ARG);
    invalid = *board;
    invalid.ptt = invalid.dac_out;
    assert(ptt_init(&invalid) == ESP_ERR_INVALID_ARG);
    assert(!osvx_board_by_name("kv4p_v2_0c")->ptt_active_high);
    assert(!osvx_board_by_name("kv4p_v2_0d")->ptt_active_high);
    assert(!osvx_board_by_name("kv4p_v2_0c")->trx_hl_high_power_level);
    assert(!osvx_board_by_name("kv4p_v2_0d")->trx_hl_high_power_level);
    puts("PTT and SQL tests passed");
    return 0;
}
