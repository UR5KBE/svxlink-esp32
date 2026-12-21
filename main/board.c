/*
 * OpenSVX - board profiles
 *
 * The table below is data-driven so new boards only need a new entry.
 * Pin numbers for kv4p HT come from its GPLv3 hardware description
 * (VanceVagell/kv4p-ht): SA818 UART 16/17, PTT 18, PD 19, SQ 32 (v1)
 * or 4 (v2), H/L 23 active-low on v2, audio DAC 25 / ADC 34, and
 * the 1.75 V ADC bias on GPIO26.
 *
 * Pin numbers for esp32dr are the ones confirmed in the target firmware's
 * boot log: PTT=32, SQL=33, RX_LED=2, TX_LED=4. The remaining pins are
 * typical wiring and may be overridden from config.
 */
#include <string.h>

#include "sdkconfig.h"
#include "driver/gpio.h"

#include "opensvx.h"

#define NONE (-1)

static const osvx_board_t s_boards[] = {
    {
        .name = "esp32dr_simple",
        .variant = "ESP32DR Simple",
        .audio = OSVX_AUDIO_I2S,
        .codec = "wm8978",
        .ptt = 32, .sql = 33, .rx_led = 2, .tx_led = 4,
        .i2s_bck = 18, .i2s_ws = 23, .i2s_dout = 27, .i2s_din = 14,
        .i2s_mclk = NONE,
        .i2c_sda = 21, .i2c_scl = 22,
        .trx_tx = 17, .trx_rx = 16, .trx_hl = 5, .trx_pd = NONE,
        .trx_hl_high_power_level = true,
        .boot = 0,
        .dac_out = NONE, .adc_in = NONE, .adc_bias_out = NONE, .adc_bias_mv = 0,
        .phys_ptt1 = NONE, .phys_ptt2 = NONE, .neopixel = NONE,
        .hw_ver0 = NONE, .hw_ver1 = NONE,
        .ptt_active_high = true,
        .sql_active_high = false,
        .led_active_high = true,
        .sample_rate = 48000,
    },
    {
        .name = "kv4p_v1",
        .variant = "kv4p HT v1",
        .audio = OSVX_AUDIO_DAC_ADC,
        .codec = "sa818",
        .ptt = 18, .sql = 32, .rx_led = 2, .tx_led = 2,
        .i2s_bck = NONE, .i2s_ws = NONE, .i2s_dout = NONE, .i2s_din = NONE,
        .i2s_mclk = NONE,
        .i2c_sda = NONE, .i2c_scl = NONE,
        .trx_tx = 17, .trx_rx = 16, .trx_hl = NONE, .trx_pd = 19,
        .trx_hl_high_power_level = false,
        .boot = 0,
        .dac_out = 25, .adc_in = 34, .adc_bias_out = 26, .adc_bias_mv = 1750,
        .phys_ptt1 = 5, .phys_ptt2 = 33, .neopixel = 13,
        .hw_ver0 = 39, .hw_ver1 = 36,
        .ptt_active_high = false,
        .sql_active_high = false,
        .led_active_high = true,
        .sample_rate = 16000,
    },
    {
        .name = "kv4p_v2_0c",
        .variant = "kv4p HT v2.0C",
        .audio = OSVX_AUDIO_DAC_ADC,
        .codec = "sa818",
        .ptt = 18, .sql = 4, .rx_led = 2, .tx_led = 2,
        .i2s_bck = NONE, .i2s_ws = NONE, .i2s_dout = NONE, .i2s_din = NONE,
        .i2s_mclk = NONE,
        .i2c_sda = NONE, .i2c_scl = NONE,
        .trx_tx = 17, .trx_rx = 16, .trx_hl = 23, .trx_pd = 19,
        .trx_hl_high_power_level = false,
        .boot = 0,
        .dac_out = 25, .adc_in = 34, .adc_bias_out = 26, .adc_bias_mv = 1750,
        .phys_ptt1 = 5, .phys_ptt2 = 33, .neopixel = 13,
        .hw_ver0 = 39, .hw_ver1 = 36,
        .ptt_active_high = false,
        .sql_active_high = false,
        .led_active_high = true,
        .sample_rate = 16000,
    },
    {
        .name = "kv4p_v2_0d",
        .variant = "kv4p HT v2.0D",
        .audio = OSVX_AUDIO_DAC_ADC,
        .codec = "sa818",
        .ptt = 18, .sql = 4, .rx_led = 2, .tx_led = 2,
        .i2s_bck = NONE, .i2s_ws = NONE, .i2s_dout = NONE, .i2s_din = NONE,
        .i2s_mclk = NONE,
        .i2c_sda = NONE, .i2c_scl = NONE,
        .trx_tx = 17, .trx_rx = 16, .trx_hl = 23, .trx_pd = 19,
        .trx_hl_high_power_level = false,
        .boot = 0,
        .dac_out = 25, .adc_in = 34, .adc_bias_out = 26, .adc_bias_mv = 1750,
        .phys_ptt1 = 5, .phys_ptt2 = 33, .neopixel = 13,
        .hw_ver0 = 39, .hw_ver1 = 36,
        .ptt_active_high = false,
        .sql_active_high = false,
        .led_active_high = true,
        .sample_rate = 16000,
    },
    {
        .name = "generic",
        .variant = "Generic ESP32",
        .audio = OSVX_AUDIO_NONE,
        .codec = "none",
        .ptt = NONE, .sql = NONE, .rx_led = NONE, .tx_led = NONE,
        .i2s_bck = NONE, .i2s_ws = NONE, .i2s_dout = NONE, .i2s_din = NONE,
        .i2s_mclk = NONE,
        .i2c_sda = NONE, .i2c_scl = NONE,
        .trx_tx = NONE, .trx_rx = NONE, .trx_hl = NONE, .trx_pd = NONE,
        .trx_hl_high_power_level = false,
        .boot = 0,
        .dac_out = NONE, .adc_in = NONE, .adc_bias_out = NONE, .adc_bias_mv = 0,
        .phys_ptt1 = NONE, .phys_ptt2 = NONE, .neopixel = NONE,
        .hw_ver0 = NONE, .hw_ver1 = NONE,
        .ptt_active_high = true,
        .sql_active_high = false,
        .led_active_high = true,
        .sample_rate = 48000,
    },
};

#define BOARD_COUNT ((int)(sizeof(s_boards) / sizeof(s_boards[0])))

int osvx_board_count(void)
{
    return BOARD_COUNT;
}

const osvx_board_t *osvx_board_at(int index)
{
    if (index < 0 || index >= BOARD_COUNT) {
        return &s_boards[BOARD_COUNT - 1];
    }
    return &s_boards[index];
}

const osvx_board_t *osvx_board_default(void)
{
    return &s_boards[BOARD_COUNT - 1];
}

const osvx_board_t *osvx_board_by_name(const char *name)
{
    if (name == NULL || name[0] == '\0' || strcmp(name, "auto") == 0) {
        return osvx_board_detect();
    }
    /* kv4p HT PCB revisions 1.7 / 1.7b belong to the v1 hardware family. */
    if (strcmp(name, "kv4p_1_7b") == 0 || strcmp(name, "kv4p_v1_7b") == 0) {
        name = "kv4p_v1";
    }
    for (int i = 0; i < BOARD_COUNT; i++) {
        if (strcmp(s_boards[i].name, name) == 0) {
            return &s_boards[i];
        }
    }
    return osvx_board_default();
}

const osvx_board_t *osvx_board_detect(void)
{
    /* kv4p HT encodes the board revision on two input pins:
     *   0x00 v1, 0xFF v2.0C, 0xF0 v2.0D.  Any other reading means the
     *   pins are not populated (not a kv4p board). */
    int v0 = (int)gpio_get_level(39);
    int v1 = (int)gpio_get_level(36);
    int ver = (v0 ? 0x0F : 0x00) | (v1 ? 0xF0 : 0x00);

    if (ver == 0x00) return osvx_board_by_name("kv4p_v1");
    if (ver == 0xFF) return osvx_board_by_name("kv4p_v2_0c");
    if (ver == 0xF0) return osvx_board_by_name("kv4p_v2_0d");
    return osvx_board_by_name(CONFIG_OSVX_DEFAULT_BOARD);
}

/* Map override index to the matching struct field. */
static void apply_override(osvx_board_t *b, int id, int value)
{
    switch (id) {
    case OSVX_GPIO_PTT:        b->ptt = value; break;
    case OSVX_GPIO_SQL:        b->sql = value; break;
    case OSVX_GPIO_RX_LED:     b->rx_led = value; break;
    case OSVX_GPIO_TX_LED:     b->tx_led = value; break;
    case OSVX_GPIO_I2S_BCK:    b->i2s_bck = value; break;
    case OSVX_GPIO_I2S_WS:     b->i2s_ws = value; break;
    case OSVX_GPIO_I2S_DOUT:   b->i2s_dout = value; break;
    case OSVX_GPIO_I2S_DIN:    b->i2s_din = value; break;
    case OSVX_GPIO_I2S_MCLK:   b->i2s_mclk = value; break;
    case OSVX_GPIO_I2C_SDA:    b->i2c_sda = value; break;
    case OSVX_GPIO_I2C_SCL:    b->i2c_scl = value; break;
    case OSVX_GPIO_TRX_TX:     b->trx_tx = value; break;
    case OSVX_GPIO_TRX_RX:     b->trx_rx = value; break;
    case OSVX_GPIO_TRX_HL:     b->trx_hl = value; break;
    case OSVX_GPIO_TRX_PD:     b->trx_pd = value; break;
    case OSVX_GPIO_BOOT:       b->boot = value; break;
    case OSVX_GPIO_DAC_OUT:    b->dac_out = value; break;
    case OSVX_GPIO_ADC_IN:     b->adc_in = value; break;
    case OSVX_GPIO_PHYS_PTT1:  b->phys_ptt1 = value; break;
    case OSVX_GPIO_PHYS_PTT2:  b->phys_ptt2 = value; break;
    case OSVX_GPIO_PIXELS:     b->neopixel = value; break;
    case OSVX_GPIO_HW_VER0:    b->hw_ver0 = value; break;
    case OSVX_GPIO_HW_VER1:    b->hw_ver1 = value; break;
    default: break;
    }
}

void osvx_board_resolve(const osvx_board_t *profile, const int gpio[OSVX_GPIO_COUNT],
                        osvx_board_t *out)
{
    *out = *profile;
    if (gpio == NULL) {
        return;
    }
    for (int i = 0; i < OSVX_GPIO_COUNT; i++) {
        if (gpio[i] >= 0) {
            apply_override(out, i, gpio[i]);
        }
    }
}
