#include "svx_radio.h"

#include <string.h>
#include <math.h>

#include "driver/dac.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/adc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "opus.h"

#define OPUS_FRAME_SAMPLES 320
#define OPUS_SAMPLE_RATE 16000

static const char *TAG = "svx_radio";
static svx_config_t radio_config;
static OpusEncoder *opus_encoder;
static OpusDecoder *opus_decoder;
static bool ptt_enabled;
static QueueHandle_t pcm_rx_queue;
static TaskHandle_t tx_task_handle;

static dac_channel_t dac_channel_for_gpio(int gpio)
{
    if (gpio == 26) {
        return DAC_CHANNEL_2;
    }
    return DAC_CHANNEL_1;
}

static adc1_channel_t adc_channel_for_gpio(int gpio)
{
    switch (gpio) {
        case 36: return ADC1_CHANNEL_0;
        case 37: return ADC1_CHANNEL_1;
        case 38: return ADC1_CHANNEL_2;
        case 39: return ADC1_CHANNEL_3;
        case 32: return ADC1_CHANNEL_4;
        case 33: return ADC1_CHANNEL_5;
        case 34: return ADC1_CHANNEL_6;
        case 35: return ADC1_CHANNEL_7;
        default: return ADC1_CHANNEL_6;
    }
}

static void sa818_set_frequency(void)
{
    char command[96];
    snprintf(command, sizeof(command),
             "AT+DMOSETGROUP=0,%03.3f,%03.3f,%03.3f,%u,%u\r\n",
             radio_config.frequency_mhz,
             radio_config.frequency_mhz,
             radio_config.frequency_mhz,
             radio_config.tx_ctcss,
             radio_config.rx_ctcss);
    uart_write_bytes(UART_NUM_1, command, strlen(command));
    uart_write_bytes(UART_NUM_1, "AT+DMOSETVOLUME=", 16);
    char volume[16];
    snprintf(volume, sizeof(volume), "%u\r\n", radio_config.volume);
    uart_write_bytes(UART_NUM_1, volume, strlen(volume));
}

static void radio_tx_task(void *arg)
{
    (void)arg;
    int16_t pcm[OPUS_FRAME_SAMPLES];
    uint8_t opus[256];
    for (;;) {
        if (!ptt_enabled && svx_radio_get_ptt() == false) {
            for (int i = 0; i < OPUS_FRAME_SAMPLES; ++i) {
                pcm[i] = (int16_t)adc1_get_raw(adc_channel_for_gpio(
                              radio_config.audio_rx_adc_gpio));
            }
            int64_t sum = 0;
            for (int i = 0; i < OPUS_FRAME_SAMPLES; ++i) {
                int16_t sample = pcm[i] - 2048;
                pcm[i] = sample * 16;
                sum += sample > 0 ? sample : -sample;
            }
            if (opus_encoder != NULL && sum > 100000) {
                opus_int32 encoded =
                    opus_encode(opus_encoder, pcm, OPUS_FRAME_SAMPLES,
                                opus, sizeof(opus));
                if (encoded > 0) {
                    extern void svx_reflector_send_audio(
                        const uint8_t *opus, size_t size);
                    svx_reflector_send_audio(opus, (size_t)encoded);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void radio_pcm_task(void *arg)
{
    (void)arg;
    int16_t pcm[OPUS_FRAME_SAMPLES];
    for (;;) {
        if (xQueueReceive(pcm_rx_queue, pcm, pdMS_TO_TICKS(100)) == pdTRUE) {
            dac_channel_t dac = dac_channel_for_gpio(
                radio_config.audio_tx_dac_gpio);
            for (int i = 0; i < OPUS_FRAME_SAMPLES; ++i) {
                int32_t value = ((int32_t)pcm[i] + 32768) / 256;
                if (value < 0) value = 0;
                if (value > 255) value = 255;
                dac_output_voltage(dac, (uint8_t)value);
                esp_rom_delay_us(62);
            }
        }
    }
}

void svx_radio_set_ptt(bool enabled)
{
    ptt_enabled = enabled;
    gpio_set_level(radio_config.ptt_gpio, enabled ? 1 : 0);
}

bool svx_radio_get_ptt(void)
{
    return ptt_enabled;
}

void svx_radio_on_network_audio(const uint8_t *opus, size_t size)
{
    if (opus_decoder == NULL || opus == NULL || size == 0) {
        return;
    }
    int16_t pcm[OPUS_FRAME_SAMPLES];
    opus_int32 decoded = opus_decode(opus_decoder, opus, (opus_int32)size,
                                     pcm, OPUS_FRAME_SAMPLES, 0);
    if (decoded > 0) {
        if (decoded > OPUS_FRAME_SAMPLES) {
            decoded = OPUS_FRAME_SAMPLES;
        }
        xQueueSend(pcm_rx_queue, pcm, 0);
    }
}

bool svx_radio_init(const svx_config_t *config)
{
    memcpy(&radio_config, config, sizeof(radio_config));

    gpio_config_t ptt = {
        .pin_bit_mask = 1ULL << radio_config.ptt_gpio,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&ptt);
    svx_radio_set_ptt(false);

    uart_config_t uart = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE
    };
    uart_param_config(UART_NUM_1, &uart);
    uart_set_pin(UART_NUM_1, radio_config.uart_tx_gpio,
                 radio_config.uart_rx_gpio,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(UART_NUM_1, 1024, 0, 0, NULL, 0);
    sa818_set_frequency();

    adc1_config_width(ADC_WIDTH_BIT_12);
    adc1_config_channel_atten(adc_channel_for_gpio(
                                  radio_config.audio_rx_adc_gpio),
                              ADC_ATTEN_DB_11);

    dac_output_enable(dac_channel_for_gpio(
                          radio_config.audio_tx_dac_gpio));

    int opus_error = OPUS_OK;
    opus_encoder =
        opus_encoder_create(OPUS_SAMPLE_RATE, 1,
                            OPUS_APPLICATION_VOIP, &opus_error);
    if (opus_error == OPUS_OK && opus_encoder != NULL) {
        opus_encoder_ctl(opus_encoder,
                         OPUS_SET_BITRATE(radio_config.opus_bitrate *
                                          1000));
        opus_encoder_ctl(opus_encoder,
                         OPUS_SET_COMPLEXITY(5));
    } else {
        ESP_LOGE(TAG, "Cannot create Opus encoder");
    }

    opus_error = OPUS_OK;
    opus_decoder =
        opus_decoder_create(OPUS_SAMPLE_RATE, 1, &opus_error);
    if (opus_error != OPUS_OK || opus_decoder == NULL) {
        ESP_LOGE(TAG, "Cannot create Opus decoder");
    }

    pcm_rx_queue = xQueueCreate(4, OPUS_FRAME_SAMPLES * sizeof(int16_t));
    xTaskCreate(radio_tx_task, "radio_tx", 8192,
                NULL, 4, &tx_task_handle);
    xTaskCreate(radio_pcm_task, "radio_pcm", 4096,
                NULL, 4, NULL);
    ESP_LOGI(TAG, "SA818 radio and audio initialized");
    return opus_encoder != NULL && opus_decoder != NULL;
}
