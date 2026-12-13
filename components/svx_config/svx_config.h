#ifndef SVX_CONFIG_H
#define SVX_CONFIG_H

#include <stdint.h>
#include <stdbool.h>

#define SVX_CONFIG_STR_MAX 96

typedef struct {
    char ssid[SVX_CONFIG_STR_MAX];
    char wifi_password[SVX_CONFIG_STR_MAX];
    char reflector_host[SVX_CONFIG_STR_MAX];
    uint16_t reflector_port;
    char callsign[32];
    char reflector_password[SVX_CONFIG_STR_MAX];
    uint32_t talk_group;
    char sa818_model[16];
    double frequency_mhz;
    uint8_t rx_ctcss;
    uint8_t tx_ctcss;
    uint8_t volume;
    int ptt_gpio;
    int sql_gpio;
    int pd_gpio;
    int hl_gpio;
    int uart_tx_gpio;
    int uart_rx_gpio;
    int audio_tx_dac_gpio;
    int audio_rx_adc_gpio;
    uint8_t opus_bitrate;
} svx_config_t;

void svx_config_defaults(svx_config_t *config);
bool svx_config_load(svx_config_t *config);
bool svx_config_save(const svx_config_t *config);

#endif
