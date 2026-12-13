/*
 * OpenSVX - audio engine
 *
 * Two hardware backends:
 *   I2S      external codec at 48 kHz (esp32dr and similar boards)
 *   DAC/ADC  built-in 8-bit DAC + ADC (kv4p HT), sampled at 8 kHz
 *
 * Opus always runs at 48 kHz mono, 20 ms frames. The DAC/ADC backend
 * upsamples/downsamples by 6 with a simple hold/average filter, which is
 * adequate for narrowband voice.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/dac_oneshot.h"
#include "driver/i2s_std.h"
#include "esp_rom_sys.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "audio.h"
#include "dtmf.h"
#include "opensvx.h"
#include "opus_codec.h"
#include "ptt.h"
#include "reflector.h"
#include "settings.h"

static const char *TAG = OSVX_TAG;

#define OPUS_RATE       48000
#define OPUS_FRAME      960
#define NATIVE_RATE     8000
#define NATIVE_FRAME    160
#define TX_TAIL_MS      350
#define RX_LED_MS       400
#define REMOTE_TX_TAIL_MS 350

#define RXQ_DEPTH       12
#define RXQ_MAX         512

/* DAC/ADC backend timing. One tick is 1 ms (CONFIG_FREERTOS_HZ=1000) and
 * carries NATIVE_RATE/1000 samples. The step is slightly shorter than a real
 * sample period so the task finishes each tick early and the idle task still
 * gets CPU time for the task watchdog. */
#define IO_STEP_US      120
#define IO_PER_TICK     (NATIVE_RATE / 1000)
#define RX_RING         (NATIVE_FRAME * 8)

typedef struct {
    uint16_t len;
    uint8_t  data[RXQ_MAX];
} rx_item_t;

typedef struct {
    int16_t pcm[NATIVE_FRAME];
} mic_frame_t;

static const osvx_board_t *s_board;
static osvx_audio_backend_t s_backend;

static i2s_chan_handle_t s_i2s_tx;
static i2s_chan_handle_t s_i2s_rx;

static adc_oneshot_unit_handle_t s_adc;
static adc_channel_t s_adc_ch;
static dac_oneshot_handle_t s_dac;
static bool s_adc_ready;
static bool s_dac_ready;

static QueueHandle_t s_rxq;
static QueueHandle_t s_micq;
static TaskHandle_t  s_tx_task;
static TaskHandle_t  s_rx_task;
static TaskHandle_t  s_io_task;
static volatile bool s_running;

/* Decoded 8 kHz audio waiting for the DAC, written by the RX task and read by
 * the I/O task. Guarded by a spinlock because both run on different cores. */
static int16_t s_rxring[RX_RING];
static volatile int s_rx_head;
static volatile int s_rx_tail;
static portMUX_TYPE s_ring_lock = portMUX_INITIALIZER_UNLOCKED;

static int64_t s_last_sql_ms;
static volatile bool s_rx_active;
static volatile bool s_remote_audio_seen;
static volatile TickType_t s_remote_last_audio_tick;
static volatile bool s_remote_ptt;

/* DTMF command buffer */
static char s_dtmf[12];
static int  s_dtmf_len;

/* ------------------------------------------------------------------ */
/* Resampling helpers                                                  */
/* ------------------------------------------------------------------ */

static void upsample6(const int16_t *in, int n, int16_t *out)
{
    for (int i = 0; i < n; i++) {
        int16_t v = in[i];
        for (int k = 0; k < 6; k++) {
            out[i * 6 + k] = v;
        }
    }
}

static void downsample6(const int16_t *in, int n_in, int16_t *out)
{
    int n = n_in / 6;
    for (int i = 0; i < n; i++) {
        int32_t acc = 0;
        for (int k = 0; k < 6; k++) {
            acc += in[i * 6 + k];
        }
        out[i] = (int16_t)(acc / 6);
    }
}

static void dtmf_from_48k(const int16_t *pcm, int n, int16_t *tmp)
{
    if (n < 6) {
        return;
    }
    downsample6(pcm, n, tmp);
    dtmf_feed(tmp, (size_t)(n / 6));
}

/* ------------------------------------------------------------------ */
/* DTMF commands                                                       */
/* ------------------------------------------------------------------ */

static void on_dtmf(char digit, void *arg)
{
    (void)arg;
    osvx_config_t *cfg = settings_mut();
    if (!cfg->dtmf_enable) {
        return;
    }

    if (digit == '*') {
        s_dtmf_len = 0;
        return;
    }
    if (digit == '#') {
        if (s_dtmf_len > 0) {
            s_dtmf[s_dtmf_len] = '\0';
            uint32_t tg = (uint32_t)strtoul(s_dtmf, NULL, 10);
            if (tg > 0) {
                cfg->tg = tg;
                settings_save();
                reflector_select_tg(tg);
                ESP_LOGI(TAG, "DTMF: select TG %u", (unsigned)tg);
            }
        }
        s_dtmf_len = 0;
        return;
    }
    if (digit >= '0' && digit <= '9' && s_dtmf_len < (int)sizeof(s_dtmf) - 1) {
        s_dtmf[s_dtmf_len++] = digit;
    }
}

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

static void write_i2s(const int16_t *pcm, int n)
{
    if (s_i2s_tx == NULL) {
        return;
    }
    size_t written = 0;
    i2s_channel_write(s_i2s_tx, pcm, (size_t)n * sizeof(int16_t), &written,
                      pdMS_TO_TICKS(100));
}

static void dac_out_sample(int16_t sample)
{
    if (!s_dac_ready) {
        return;
    }
    int v = (sample >> 8) + 128;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    dac_oneshot_output_voltage(s_dac, (uint8_t)v);
}

/* Append PCM to the DAC ring, dropping the oldest samples when the consumer
 * falls behind (e.g. after a Wi-Fi burst). */
static void rx_ring_push(const int16_t *pcm, int n)
{
    taskENTER_CRITICAL(&s_ring_lock);
    for (int i = 0; i < n; i++) {
        int next = (s_rx_head + 1) % RX_RING;
        if (next == s_rx_tail) {
            s_rx_tail = (s_rx_tail + 1) % RX_RING;
        }
        s_rxring[s_rx_head] = pcm[i];
        s_rx_head = next;
    }
    taskEXIT_CRITICAL(&s_ring_lock);
}

static bool rx_ring_pop(int16_t *sample)
{
    bool ok = false;

    taskENTER_CRITICAL(&s_ring_lock);
    if (s_rx_tail != s_rx_head) {
        *sample = s_rxring[s_rx_tail];
        s_rx_tail = (s_rx_tail + 1) % RX_RING;
        ok = true;
    }
    taskEXIT_CRITICAL(&s_ring_lock);
    return ok;
}

static void apply_gain(int16_t *pcm, int n)
{
    int vol = settings_get()->volume;
    float gain = (float)vol / 70.0f;
    if (gain > 1.8f) gain = 1.8f;
    if (gain < 0.1f) gain = 0.1f;
    for (int i = 0; i < n; i++) {
        int32_t v = (int32_t)((float)pcm[i] * gain);
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        pcm[i] = (int16_t)v;
    }
}

void audio_play_opus(const uint8_t *data, size_t len, void *arg)
{
    (void)arg;
    if (!s_running || s_rxq == NULL) {
        return;
    }
    if (data == NULL || len == 0) {
        return;
    }
    if (len > RXQ_MAX) {
        return;
    }
    s_remote_audio_seen = true;
    s_remote_last_audio_tick = xTaskGetTickCount();
    rx_item_t item;
    item.len = (uint16_t)len;
    memcpy(item.data, data, len);
    if (xQueueSend(s_rxq, &item, 0) != pdTRUE) {
        rx_item_t drop;
        xQueueReceive(s_rxq, &drop, 0);
        xQueueSend(s_rxq, &item, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

static int read_i2s(int16_t *pcm, int samples, int timeout_ms)
{
    if (s_i2s_rx == NULL) {
        return 0;
    }
    size_t got = 0;
    esp_err_t err = i2s_channel_read(s_i2s_rx, pcm,
                                     (size_t)samples * sizeof(int16_t), &got,
                                     pdMS_TO_TICKS(timeout_ms));
    if (err != ESP_OK) {
        return 0;
    }
    return (int)(got / sizeof(int16_t));
}

/* ------------------------------------------------------------------ */
/* Tasks                                                               */
/* ------------------------------------------------------------------ */

/*
 * Single 8 kHz I/O task for the DAC/ADC backend. It writes one DAC sample and
 * reads one ADC sample every IO_STEP_US, then waits for the next 1 ms tick.
 * Having one task do both keeps the sample clocks aligned and leaves GPIO
 * interrupts and the idle task enough CPU time.
 */
static void io_task(void *arg)
{
    (void)arg;
    static int16_t mic[NATIVE_FRAME];
    int mic_len = 0;
    int64_t next_us = esp_timer_get_time();
    TickType_t last_wake = xTaskGetTickCount();

    ESP_LOGI(TAG, "audio I/O task started (%d Hz)", NATIVE_RATE);
    while (s_running) {
        for (int i = 0; i < IO_PER_TICK; i++) {
            int16_t sample = 0;
            rx_ring_pop(&sample);
            dac_out_sample(sample);

            if (s_adc_ready) {
                int raw = 0;
                if (adc_oneshot_read(s_adc, s_adc_ch, &raw) == ESP_OK) {
                    mic[mic_len++] = (int16_t)((raw - 2048) * 16);
                }
            }

            next_us += IO_STEP_US;
            int64_t now = esp_timer_get_time();
            if (next_us > now) {
                esp_rom_delay_us((uint32_t)(next_us - now));
            } else if (now - next_us > 20000) {
                next_us = now;      /* resynchronise after a long stall */
            }
        }

        if (mic_len >= NATIVE_FRAME) {
            mic_frame_t frame;
            memcpy(frame.pcm, mic, sizeof(frame.pcm));
            if (xQueueSend(s_micq, &frame, 0) != pdTRUE) {
                mic_frame_t drop;
                xQueueReceive(s_micq, &drop, 0);
                xQueueSend(s_micq, &frame, 0);
            }
            dtmf_feed(mic, NATIVE_FRAME);
            mic_len = 0;
        }
        xTaskDelayUntil(&last_wake, 1);
    }
    vTaskDelete(NULL);
}

static void tx_task(void *arg)
{
    (void)arg;
    static int16_t native[NATIVE_FRAME];
    static int16_t pcm48[OPUS_FRAME];
    static int16_t tmp8[NATIVE_FRAME];
    uint8_t opus[400];

    ESP_LOGI(TAG, "audio TX task started");
    while (s_running) {
        TickType_t tick = xTaskGetTickCount();
        bool remote_audio_recent = s_remote_audio_seen &&
            (TickType_t)(tick - s_remote_last_audio_tick) <
                pdMS_TO_TICKS(REMOTE_TX_TAIL_MS);
        bool remote_tx = reflector_remote_tx() || remote_audio_recent;
        if (remote_tx && !s_remote_ptt) {
            s_remote_ptt = true;
            ptt_set(true);
            ptt_leds(false, true);
        } else if (!remote_tx && s_remote_ptt) {
            s_remote_ptt = false;
            if (!ptt_sql_open() && !ptt_physical_pressed()) {
                ptt_set(false);
            }
            ptt_leds(s_rx_active, ptt_get());
        }

        int n48 = 0;

        if (s_backend == OSVX_AUDIO_I2S) {
            int n = read_i2s(pcm48, OPUS_FRAME, 200);
            if (n <= 0) {
                continue;
            }
            n48 = n;
            dtmf_from_48k(pcm48, n48, tmp8);
        } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
            mic_frame_t frame;
            if (xQueueReceive(s_micq, &frame, pdMS_TO_TICKS(60)) != pdTRUE) {
                continue;
            }
            memcpy(native, frame.pcm, sizeof(native));
            upsample6(native, NATIVE_FRAME, pcm48);
            n48 = OPUS_FRAME;
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        for (int i = n48; i < OPUS_FRAME; i++) {
            pcm48[i] = 0;
        }

        bool sql = ptt_sql_open();
        bool phys = ptt_physical_pressed();
        int64_t now = esp_timer_get_time() / 1000;
        if (sql || phys) {
            s_last_sql_ms = now;
        }

        bool tail = (now - s_last_sql_ms) < TX_TAIL_MS;
        bool may_tx = (sql || phys || tail) && !reflector_remote_tx() &&
                      !s_remote_ptt && reflector_ready();

        if (!may_tx) {
            if (ptt_get() && !s_remote_ptt) {
                ptt_set(false);
            }
            ptt_leds(s_rx_active, s_remote_ptt);
            continue;
        }

        if (!ptt_get()) {
            ptt_set(true);
        }
        ptt_leds(false, true);

        int enc = opus_codec_encode(pcm48, OPUS_FRAME, opus, sizeof(opus));
        if (enc > 0) {
            reflector_send_audio(opus, (size_t)enc);
        }
    }
    vTaskDelete(NULL);
}

static void rx_task(void *arg)
{
    (void)arg;
    static int16_t pcm48[OPUS_FRAME];
    static int16_t pcm8[NATIVE_FRAME];
    rx_item_t item;
    int64_t last_audio = 0;

    ESP_LOGI(TAG, "audio RX task started");
    while (s_running) {
        if (xQueueReceive(s_rxq, &item, pdMS_TO_TICKS(40)) == pdTRUE) {
            int n = opus_codec_decode(item.data, item.len, pcm48, OPUS_FRAME);
            if (n > 0) {
                apply_gain(pcm48, n);
                if (s_backend == OSVX_AUDIO_I2S) {
                    write_i2s(pcm48, n);
                } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
                    downsample6(pcm48, n, pcm8);
                    rx_ring_push(pcm8, n / 6);
                }
                last_audio = esp_timer_get_time() / 1000;
                s_rx_active = true;
                ptt_leds(!s_remote_ptt, ptt_get());
            }
        }

        int64_t now = esp_timer_get_time() / 1000;
        if (s_rx_active && now - last_audio > RX_LED_MS) {
            s_rx_active = false;
            ptt_leds(false, ptt_get());
        }
    }
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/* Hardware setup                                                      */
/* ------------------------------------------------------------------ */

static esp_err_t init_i2s(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 480;

    esp_err_t err = i2s_new_channel(&chan, &s_i2s_tx, &s_i2s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel: %s", esp_err_to_name(err));
        return err;
    }

    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(OPUS_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                       I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = s_board->i2s_mclk >= 0 ? s_board->i2s_mclk : I2S_GPIO_UNUSED,
            .bclk = s_board->i2s_bck >= 0 ? s_board->i2s_bck : I2S_GPIO_UNUSED,
            .ws = s_board->i2s_ws >= 0 ? s_board->i2s_ws : I2S_GPIO_UNUSED,
            .dout = s_board->i2s_dout >= 0 ? s_board->i2s_dout : I2S_GPIO_UNUSED,
            .din = s_board->i2s_din >= 0 ? s_board->i2s_din : I2S_GPIO_UNUSED,
            .invert_flags = { false, false, false },
        },
    };

    err = i2s_channel_init_std_mode(s_i2s_tx, &cfg);
    if (err == ESP_OK) {
        err = i2s_channel_init_std_mode(s_i2s_rx, &cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s init: %s", esp_err_to_name(err));
        return err;
    }
    i2s_channel_enable(s_i2s_tx);
    i2s_channel_enable(s_i2s_rx);
    ESP_LOGI(TAG, "I2S 48 kHz BCK=%d WS=%d DOUT=%d DIN=%d",
             s_board->i2s_bck, s_board->i2s_ws, s_board->i2s_dout,
             s_board->i2s_din);
    return ESP_OK;
}

static esp_err_t init_adc(void)
{
    adc_unit_t unit = ADC_UNIT_1;
    adc_channel_t channel = ADC_CHANNEL_6;
    if (adc_oneshot_io_to_channel(s_board->adc_in, &unit, &channel) != ESP_OK ||
        unit != ADC_UNIT_1) {
        ESP_LOGE(TAG, "GPIO%d is not an ADC1 pin", s_board->adc_in);
        return ESP_ERR_INVALID_ARG;
    }

    adc_oneshot_unit_init_cfg_t ucfg = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    esp_err_t err = adc_oneshot_new_unit(&ucfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC init: %s", esp_err_to_name(err));
        return err;
    }

    adc_oneshot_chan_cfg_t ccfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    err = adc_oneshot_config_channel(s_adc, channel, &ccfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC channel init: %s", esp_err_to_name(err));
        return err;
    }
    s_adc_ch = channel;
    s_adc_ready = true;
    ESP_LOGI(TAG, "ADC1 GPIO%d sampled at %d Hz", s_board->adc_in, NATIVE_RATE);
    return ESP_OK;
}

static esp_err_t init_dac(void)
{
    if (s_board->dac_out != 25 && s_board->dac_out != 26) {
        ESP_LOGE(TAG, "GPIO%d is not a DAC pin", s_board->dac_out);
        return ESP_ERR_INVALID_ARG;
    }

    /* DAC continuous mode shares I2S0 with ADC continuous on ESP32, so use
     * the simple 8-bit DAC register interface instead. */
    dac_oneshot_config_t dc = {
        .chan_id = (s_board->dac_out == 26) ? DAC_CHAN_1 : DAC_CHAN_0,
    };
    esp_err_t err = dac_oneshot_new_channel(&dc, &s_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DAC init: %s", esp_err_to_name(err));
        return err;
    }
    dac_oneshot_output_voltage(s_dac, 128);
    s_dac_ready = true;
    ESP_LOGI(TAG, "DAC GPIO%d, direct 8-bit writes at %d Hz",
             s_board->dac_out, NATIVE_RATE);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t audio_init(const osvx_board_t *board)
{
    s_board = board;
    s_backend = board->audio;

    if (s_rxq == NULL) {
        s_rxq = xQueueCreate(RXQ_DEPTH, sizeof(rx_item_t));
        if (s_rxq == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    dtmf_init(on_dtmf, NULL);

    esp_err_t err = opus_codec_init(OPUS_RATE);
    if (err != ESP_OK) {
        return err;
    }

    if (s_backend == OSVX_AUDIO_I2S) {
        err = init_i2s();
    } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
        err = init_dac();
        if (err == ESP_OK) {
            err = init_adc();
        }
    } else {
        ESP_LOGW(TAG, "no audio backend for this board profile");
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio init failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t audio_start(void)
{
    if (s_running) {
        return ESP_OK;
    }
    s_running = true;
    if (s_micq == NULL) {
        s_micq = xQueueCreate(4, sizeof(mic_frame_t));
        if (s_micq == NULL) {
            s_running = false;
            return ESP_ERR_NO_MEM;
        }
    }
    /* The I/O task must own CPU1 so the network stack on CPU0 is never
     * delayed by the 8 kHz sample loop. */
    if (s_backend == OSVX_AUDIO_DAC_ADC) {
        if (xTaskCreatePinnedToCore(io_task, "audio_io", 4096, NULL, 9,
                                    &s_io_task, 1) != pdPASS) {
            s_running = false;
            return ESP_ERR_NO_MEM;
        }
    }
    if (xTaskCreatePinnedToCore(tx_task, "audio_tx", 8192, NULL, 7,
                                &s_tx_task, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(rx_task, "audio_rx", 6144, NULL, 7,
                                &s_rx_task, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_stop(void)
{
    s_running = false;
    vTaskDelay(pdMS_TO_TICKS(100));
    if (s_i2s_tx) {
        i2s_channel_disable(s_i2s_tx);
    }
    if (s_i2s_rx) {
        i2s_channel_disable(s_i2s_rx);
    }
    s_adc_ready = false;
}
