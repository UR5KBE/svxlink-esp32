/*
 * OpenSVX - open-source SvxReflector client for ESP32
 *
 * Common types shared by all modules. This is an independent implementation
 * written from public protocol documentation (SvxLink) and observation.
 *
 * License: TBD (see docs/LICENSING.md)
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define OSVX_VERSION       "0.2.0-test14"
#define OSVX_PROJECT_NAME  "opensvx"
#define OSVX_TAG           "osvx"

#define OSVX_MAX_MONITOR   8

/* ------------------------------------------------------------------ */
/* Board profiles                                                      */
/* ------------------------------------------------------------------ */

typedef enum {
    OSVX_AUDIO_NONE = 0,
    OSVX_AUDIO_I2S,       /* external codec (WM8978 etc.) via I2S */
    OSVX_AUDIO_DAC_ADC,   /* built-in DAC out + ADC in (kv4p HT)    */
} osvx_audio_backend_t;

/* GPIO override indices, also used by config JSON */
typedef enum {
    OSVX_GPIO_PTT = 0,
    OSVX_GPIO_SQL,
    OSVX_GPIO_RX_LED,
    OSVX_GPIO_TX_LED,
    OSVX_GPIO_I2S_BCK,
    OSVX_GPIO_I2S_WS,
    OSVX_GPIO_I2S_DOUT,
    OSVX_GPIO_I2S_DIN,
    OSVX_GPIO_I2S_MCLK,
    OSVX_GPIO_I2C_SDA,
    OSVX_GPIO_I2C_SCL,
    OSVX_GPIO_TRX_TX,
    OSVX_GPIO_TRX_RX,
    OSVX_GPIO_TRX_HL,
    OSVX_GPIO_TRX_PD,
    OSVX_GPIO_BOOT,
    OSVX_GPIO_DAC_OUT,
    OSVX_GPIO_ADC_IN,
    OSVX_GPIO_PHYS_PTT1,
    OSVX_GPIO_PHYS_PTT2,
    OSVX_GPIO_PIXELS,
    OSVX_GPIO_HW_VER0,
    OSVX_GPIO_HW_VER1,
    OSVX_GPIO_COUNT
} osvx_gpio_id_t;

typedef struct {
    const char          *name;
    const char          *variant;
    osvx_audio_backend_t audio;
    const char          *codec;

    int ptt;
    int sql;
    int rx_led;
    int tx_led;

    int i2s_bck;
    int i2s_ws;
    int i2s_dout;
    int i2s_din;
    int i2s_mclk;

    int i2c_sda;
    int i2c_scl;

    int trx_tx;
    int trx_rx;
    int trx_hl;
    int trx_pd;
    bool trx_hl_high_power_level;

    int boot;

    int dac_out;
    int adc_in;
    int adc_bias_out;
    uint16_t adc_bias_mv;

    int phys_ptt1;
    int phys_ptt2;
    int neopixel;

    int hw_ver0;
    int hw_ver1;

    bool ptt_active_high;
    bool sql_active_high;
    bool led_active_high;

    uint32_t sample_rate;
} osvx_board_t;

const osvx_board_t *osvx_board_default(void);
const osvx_board_t *osvx_board_by_name(const char *name);
const osvx_board_t *osvx_board_at(int index);
int                 osvx_board_count(void);
const osvx_board_t *osvx_board_detect(void);

/* Apply config GPIO overrides on top of a profile. */
void osvx_board_resolve(const osvx_board_t *profile, const int gpio[OSVX_GPIO_COUNT],
                        osvx_board_t *out);

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    char     board[24];
    char     callsign[16];
    char     auth_key[65];
    char     server[64];
    uint16_t port;
    uint32_t tg;
    uint32_t monitor[OSVX_MAX_MONITOR];
    int      monitor_count;

    char     wifi_ssid[33];
    char     wifi_pass[65];
    char     ap_ssid[33];
    char     ap_pass[65];
    bool     ap_fallback;

    char     node_name[32];
    char     qth[32];

    int      volume;         /* 0..100 */
    bool     dtmf_enable;
    bool     ptt_serial;     /* PTT through SA818 UART instead of GPIO */

    int      gpio[OSVX_GPIO_COUNT];   /* -1 = use profile */

    /* SA818 transceiver */
    int      trx_rx_hz;
    int      trx_tx_hz;
    int      trx_bw;         /* 0 = 12.5 kHz, 1 = 25 kHz */
    int      trx_squelch;    /* 0..8 */
    int      trx_ctcss_tx;   /* index into SA818 CTCSS table, 0 = none */
    int      trx_ctcss_rx;
    int      trx_power;      /* 1..8 (H/L modules only on/off) */

    /* Optional status display */
    int      disp_type;      /* 0 none, 1 ILI9341, 2 ST7735 */
    int      disp_sck;
    int      disp_mosi;
    int      disp_dc;
    int      disp_cs;
    int      disp_rst;
    int      disp_bl;
    int      disp_w;
    int      disp_h;
} osvx_config_t;
