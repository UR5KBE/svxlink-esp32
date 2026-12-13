#include "svx_config.h"

#include <string.h>

#include "nvs_flash.h"
#include "nvs.h"

#define NVS_NAMESPACE "svx_node"

void svx_config_defaults(svx_config_t *config)
{
    memset(config, 0, sizeof(*config));
    strlcpy(config->reflector_host, "reflector.svxlink.org",
            sizeof(config->reflector_host));
    config->reflector_port = 5300;
    strlcpy(config->callsign, "N0CALL", sizeof(config->callsign));
    strlcpy(config->sa818_model, "SA818", sizeof(config->sa818_model));
    config->frequency_mhz = 145.100;
    config->volume = 4;
    config->ptt_gpio = 18;
    config->sql_gpio = 32;
    config->pd_gpio = 19;
    config->hl_gpio = -1;
    config->uart_tx_gpio = 17;
    config->uart_rx_gpio = 16;
    config->audio_tx_dac_gpio = 25;
    config->audio_rx_adc_gpio = 34;
    config->opus_bitrate = 12;
}

bool svx_config_load(svx_config_t *config)
{
    svx_config_defaults(config);

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }

#define LOAD_STR(name, field) \
    nvs_get_str(handle, name, field, &(size_t){sizeof(field)})
#define LOAD_U16(name, field) nvs_get_u16(handle, name, &(field))
#define LOAD_U32(name, field) nvs_get_u32(handle, name, &(field))
#define LOAD_I32(name, field) nvs_get_i32(handle, name, &(field))
#define LOAD_U8(name, field) nvs_get_u8(handle, name, &(field))

    size_t dummy = sizeof(config->ssid);
    nvs_get_str(handle, "ssid", config->ssid, &dummy);
    dummy = sizeof(config->wifi_password);
    nvs_get_str(handle, "wifi_password", config->wifi_password, &dummy);
    dummy = sizeof(config->reflector_host);
    nvs_get_str(handle, "reflector_host", config->reflector_host, &dummy);
    dummy = sizeof(config->callsign);
    nvs_get_str(handle, "callsign", config->callsign, &dummy);
    dummy = sizeof(config->reflector_password);
    nvs_get_str(handle, "reflector_password", config->reflector_password, &dummy);
    dummy = sizeof(config->sa818_model);
    nvs_get_str(handle, "sa818_model", config->sa818_model, &dummy);

    LOAD_U16("reflector_port", config->reflector_port);
    LOAD_U32("talk_group", config->talk_group);
    LOAD_U8("rx_ctcss", config->rx_ctcss);
    LOAD_U8("tx_ctcss", config->tx_ctcss);
    LOAD_U8("volume", config->volume);
    LOAD_I32("ptt_gpio", config->ptt_gpio);
    LOAD_I32("sql_gpio", config->sql_gpio);
    LOAD_I32("pd_gpio", config->pd_gpio);
    LOAD_I32("hl_gpio", config->hl_gpio);
    LOAD_I32("uart_tx_gpio", config->uart_tx_gpio);
    LOAD_I32("uart_rx_gpio", config->uart_rx_gpio);
    LOAD_I32("audio_tx_dac_gpio", config->audio_tx_dac_gpio);
    LOAD_I32("audio_rx_adc_gpio", config->audio_rx_adc_gpio);
    LOAD_U8("opus_bitrate", config->opus_bitrate);
    uint32_t frequency_x1000 = 0;
    if (nvs_get_u32(handle, "frequency_x1000", &frequency_x1000) == ESP_OK &&
        frequency_x1000 >= 100000 && frequency_x1000 <= 1000000) {
        config->frequency_mhz = frequency_x1000 / 1000.0;
    }

    nvs_close(handle);
    return true;

#undef LOAD_STR
#undef LOAD_U16
#undef LOAD_U32
#undef LOAD_I32
#undef LOAD_U8
}

bool svx_config_save(const svx_config_t *config)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }

    bool ok = true;
    ok &= nvs_set_str(handle, "ssid", config->ssid) == ESP_OK;
    ok &= nvs_set_str(handle, "wifi_password", config->wifi_password) == ESP_OK;
    ok &= nvs_set_str(handle, "reflector_host", config->reflector_host) == ESP_OK;
    ok &= nvs_set_u16(handle, "reflector_port", config->reflector_port) == ESP_OK;
    ok &= nvs_set_str(handle, "callsign", config->callsign) == ESP_OK;
    ok &= nvs_set_str(handle, "reflector_password", config->reflector_password) == ESP_OK;
    ok &= nvs_set_u32(handle, "talk_group", config->talk_group) == ESP_OK;
    ok &= nvs_set_str(handle, "sa818_model", config->sa818_model) == ESP_OK;
    ok &= nvs_set_u8(handle, "rx_ctcss", config->rx_ctcss) == ESP_OK;
    ok &= nvs_set_u8(handle, "tx_ctcss", config->tx_ctcss) == ESP_OK;
    ok &= nvs_set_u8(handle, "volume", config->volume) == ESP_OK;
    ok &= nvs_set_i32(handle, "ptt_gpio", config->ptt_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "sql_gpio", config->sql_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "pd_gpio", config->pd_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "hl_gpio", config->hl_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "uart_tx_gpio", config->uart_tx_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "uart_rx_gpio", config->uart_rx_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "audio_tx_dac_gpio", config->audio_tx_dac_gpio) == ESP_OK;
    ok &= nvs_set_i32(handle, "audio_rx_adc_gpio", config->audio_rx_adc_gpio) == ESP_OK;
    ok &= nvs_set_u8(handle, "opus_bitrate", config->opus_bitrate) == ESP_OK;
    ok &= nvs_set_u32(handle, "frequency_x1000", (uint32_t)(config->frequency_mhz * 1000.0)) == ESP_OK;

    if (ok) {
        ok = nvs_commit(handle) == ESP_OK;
    }
    nvs_close(handle);
    return ok;
}
