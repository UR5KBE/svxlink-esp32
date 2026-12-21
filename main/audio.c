/*
 * OpenSVX - audio engine
 *
 * Two hardware backends:
 *   I2S      external codec at 48 kHz (esp32dr and similar boards)
 *   DAC/ADC  built-in 8-bit DAC + ADC (kv4p HT), sampled at 16 kHz
 *
 * Both backends exchange 20 ms Opus frames at 16 kHz. The KV4P ADC provides
 * PCM directly; its DAC path uses internal IMA ADPCM frames.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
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
#include "audio_resample.h"
#include "adpcm_ima.h"
#include "dtmf.h"
#include "opensvx.h"
#include "opus_codec.h"
#include "ptt.h"
#include "radio_gate.h"
#include "reflector.h"
#include "settings.h"

static const char *TAG = OSVX_TAG;

#define OPUS_RATE       16000
#define OPUS_FRAME      320
#define I2S_RATE        48000
#define NATIVE_RATE     16000
#define NATIVE_FRAME    320
#define RXQ_DEPTH       12
#define RXQ_MAX         512
#define DTMF_COMMAND_TIMEOUT_US (5000000LL)
#define DTMF_COMMAND_MAX_DIGITS 10

/* DAC/ADC backend timing: 16 samples per 1 ms FreeRTOS tick. */
#define IO_PER_TICK     (NATIVE_RATE / 1000)
#define RX_RING         (NATIVE_FRAME * 8)

typedef struct {
    uint16_t len;
    uint8_t  data[RXQ_MAX];
} rx_item_t;

typedef struct {
    int16_t pcm[NATIVE_FRAME];
    bool sql_open;
} mic_frame_t;

static const osvx_board_t *s_board;
static osvx_audio_backend_t s_backend;

static i2s_chan_handle_t s_i2s_tx;
static i2s_chan_handle_t s_i2s_rx;

static adc_oneshot_unit_handle_t s_adc;
static adc_channel_t s_adc_ch;
static dac_oneshot_handle_t s_dac;
static dac_oneshot_handle_t s_adc_bias_dac;
static bool s_adc_ready;
static bool s_dac_ready;

static QueueHandle_t s_rxq;
static QueueHandle_t s_micq;
static TaskHandle_t  s_tx_task;
static TaskHandle_t  s_rx_task;
static TaskHandle_t  s_io_task;
static atomic_bool s_running;

/* Decoded 16 kHz audio waiting for the DAC, written by the RX task and read by
 * the I/O task. Guarded by a spinlock because both run on different cores. */
static int16_t s_rxring[RX_RING];
static volatile int s_rx_head;
static volatile int s_rx_tail;
static portMUX_TYPE s_ring_lock = portMUX_INITIALIZER_UNLOCKED;

static atomic_bool s_local_active;
static atomic_uint s_local_frames_sent;
static atomic_uint s_remote_packets_received;
static atomic_uint s_remote_frames_decoded;
static atomic_uint s_remote_decode_errors;

/* DTMF command buffer */
static char s_dtmf[12];
static int  s_dtmf_len;
static bool s_dtmf_armed;
static int64_t s_dtmf_last_us;

/* KV4P voice conditioning at 16 kHz. */
static float s_dc_alpha;
static float s_dc_state;

typedef struct {
    float hp_s1, hp_s2, x1, y1, gain;
} rx_voice_t;
static rx_voice_t s_rx_voice;

#define RX_HP_B0  0.95124542f
#define RX_HP_B1 -1.90249084f
#define RX_HP_B2  0.95124542f
#define RX_HP_A1 -1.90011242f
#define RX_HP_A2  0.90486927f
#define RX_DE_B0  0.55857897f
#define RX_DE_B1 -0.19756946f
#define RX_DE_POLE 0.95000000f
#define RX_LIMIT 30000.0f
#define RX_LIMIT_RELEASE 0.000780945f

static void voice_filters_init(void)
{
    s_dc_alpha = 1.0f - expf(-1.0f /
                 (16000.0f * (0.25f / logf(2.0f))));
    s_dc_state = 0.0f;
    memset(&s_rx_voice, 0, sizeof(s_rx_voice));
    s_rx_voice.gain = 1.0f;
}

static int16_t dc_remove(int16_t input)
{
    s_dc_state = s_dc_alpha * (float)input +
                 (1.0f - s_dc_alpha) * s_dc_state;
    return (int16_t)((float)input - s_dc_state);
}

static int16_t rx_voice_process(int16_t input)
{
    float x = (float)input;
    float hp = RX_HP_B0 * x + s_rx_voice.hp_s1;
    s_rx_voice.hp_s1 = RX_HP_B1 * x - RX_HP_A1 * hp + s_rx_voice.hp_s2;
    s_rx_voice.hp_s2 = RX_HP_B2 * x - RX_HP_A2 * hp;

    float y = RX_DE_B0 * hp + RX_DE_B1 * s_rx_voice.x1 +
              RX_DE_POLE * s_rx_voice.y1;
    s_rx_voice.x1 = hp;
    s_rx_voice.y1 = y;

    float magnitude = fabsf(y);
    float target_gain = magnitude > RX_LIMIT ? RX_LIMIT / magnitude : 1.0f;
    s_rx_voice.gain = fminf(target_gain, s_rx_voice.gain +
                            RX_LIMIT_RELEASE * (1.0f - s_rx_voice.gain));
    y *= s_rx_voice.gain;
    if (y > INT16_MAX) y = INT16_MAX;
    if (y < INT16_MIN) y = INT16_MIN;
    return (int16_t)lroundf(y);
}

/* ------------------------------------------------------------------ */
/* Resampling helpers                                                  */
/* ------------------------------------------------------------------ */

static void downsample6(const int16_t *in, int n_in, int16_t *out)
{
    audio_downsample_48k_to_8k(in, (size_t)n_in, out);
}

static void dtmf_from_48k(const int16_t *pcm, int n, int16_t *tmp)
{
    if (n < 6) {
        return;
    }
    downsample6(pcm, n, tmp);
    dtmf_feed(tmp, (size_t)(n / 6));
}

static void dtmf_from_16k(const int16_t *pcm, int n, int16_t *tmp)
{
    size_t count = audio_downsample_16k_to_8k(pcm, (size_t)n, tmp);
    dtmf_feed(tmp, count);
}

/* ------------------------------------------------------------------ */
/* DTMF commands                                                       */
/* ------------------------------------------------------------------ */

static void on_dtmf(char digit, void *arg)
{
    (void)arg;
    osvx_config_t *cfg = settings_mut();
    if (!cfg->dtmf_enable) {
        s_dtmf_len = 0;
        s_dtmf_armed = false;
        return;
    }

    if (digit == '*') {
        s_dtmf_len = 0;
        s_dtmf_armed = true;
        s_dtmf_last_us = esp_timer_get_time();
        return;
    }
    if (!s_dtmf_armed) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    if (now_us - s_dtmf_last_us > DTMF_COMMAND_TIMEOUT_US) {
        s_dtmf_len = 0;
        s_dtmf_armed = false;
        return;
    }
    s_dtmf_last_us = now_us;
    if (digit == '#') {
        if (s_dtmf_len > 0 && s_dtmf_len <= DTMF_COMMAND_MAX_DIGITS) {
            s_dtmf[s_dtmf_len] = '\0';
            char *end = NULL;
            unsigned long tg = strtoul(s_dtmf, &end, 10);
            if (end != s_dtmf && *end == '\0' && tg > 0 && tg <= UINT32_MAX) {
                cfg->tg = tg;
                settings_save();
                esp_err_t err = reflector_select_tg((uint32_t)tg);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "DTMF TG select failed: %s",
                             esp_err_to_name(err));
                }
                ESP_LOGI(TAG, "DTMF: select TG %u", (unsigned)tg);
            }
        }
        s_dtmf_len = 0;
        s_dtmf_armed = false;
        return;
    }
    if (digit >= '0' && digit <= '9' &&
        s_dtmf_len < DTMF_COMMAND_MAX_DIGITS) {
        s_dtmf[s_dtmf_len++] = digit;
        return;
    }
    s_dtmf_len = 0;
    s_dtmf_armed = false;
}

static void reset_dtmf_command(void)
{
    s_dtmf_len = 0;
    s_dtmf_armed = false;
    s_dtmf_last_us = 0;
    dtmf_reset();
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

static bool rx_ring_empty(void)
{
    taskENTER_CRITICAL(&s_ring_lock);
    bool empty = s_rx_tail == s_rx_head;
    taskEXIT_CRITICAL(&s_ring_lock);
    return empty;
}

static void rx_ring_clear(void)
{
    taskENTER_CRITICAL(&s_ring_lock);
    s_rx_tail = s_rx_head;
    taskEXIT_CRITICAL(&s_ring_lock);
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
    if (len > RXQ_MAX || (len > 0 && data == NULL)) {
        return;
    }
    if (len > 0) {
        atomic_fetch_add(&s_remote_packets_received, 1);
    }
    rx_item_t item = {0};
    item.len = (uint16_t)len;
    if (len > 0) {
        memcpy(item.data, data, len);
    }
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

/* Keep ADC and DAC sampling aligned at 16 kHz, spacing each tick's samples
 * evenly to leave CPU time for GPIO interrupts and the idle task. */
static void io_task(void *arg)
{
    (void)arg;
    static int16_t mic[NATIVE_FRAME];
    int mic_len = 0;
    bool mic_sql_open = false;
    bool adc_error = false;
    TickType_t last_wake = xTaskGetTickCount();

    ESP_LOGI(TAG, "audio I/O task started (%d Hz)", NATIVE_RATE);
    while (s_running) {
        int64_t tick_start_us = esp_timer_get_time();
        for (int i = 0; i < IO_PER_TICK; i++) {
            int16_t sample = 0;
            rx_ring_pop(&sample);
            dac_out_sample(sample);

            if (s_adc_ready) {
                int raw = 0;
                if (adc_oneshot_read(s_adc, s_adc_ch, &raw) == ESP_OK) {
                    if (adc_error) {
                        ESP_LOGI(TAG, "ADC sampling recovered");
                        adc_error = false;
                    }
                    mic_sql_open |= ptt_sql_open();
                    int32_t scaled = (int32_t)dc_remove((int16_t)raw) * 16;
                    if (scaled > RX_LIMIT) scaled = RX_LIMIT;
                    if (scaled < -RX_LIMIT) scaled = -RX_LIMIT;
                    mic[mic_len++] = rx_voice_process((int16_t)scaled);
                    if (mic_len == NATIVE_FRAME) {
                        mic_frame_t frame = { .sql_open = mic_sql_open };
                        memcpy(frame.pcm, mic, sizeof(frame.pcm));
                        if (xQueueSend(s_micq, &frame, 0) != pdTRUE) {
                            mic_frame_t drop;
                            xQueueReceive(s_micq, &drop, 0);
                            xQueueSend(s_micq, &frame, 0);
                        }
                        mic_len = 0;
                        mic_sql_open = false;
                    }
                } else if (!adc_error) {
                    ESP_LOGE(TAG, "ADC sample failed");
                    adc_error = true;
                }
            }

            int64_t target_us = tick_start_us +
                                (int64_t)(i * 1000) / IO_PER_TICK;
            int64_t now_us = esp_timer_get_time();
            if (target_us > now_us) {
                esp_rom_delay_us((uint32_t)(target_us - now_us));
            }
        }

        xTaskDelayUntil(&last_wake, 1);
    }
    vTaskDelete(NULL);
}

static void tx_task(void *arg)
{
    (void)arg;
    static int16_t pcm48[960];
    static int16_t pcm16[OPUS_FRAME];
    static int16_t radio_pcm[NATIVE_FRAME];
    static int16_t dtmf_pcm[NATIVE_FRAME / 2];
    uint8_t opus[400];
    radio_gate_t gate = {0};
    bool sending = false;
    bool dtmf_was_allowed = false;

    ESP_LOGI(TAG, "audio TX task started");
    while (s_running) {
        int samples = 0;
        bool native_audio = false;
        bool sql = false;

        if (s_backend == OSVX_AUDIO_I2S) {
            int n = read_i2s(pcm48, 960, 200);
            if (n > 0) {
                samples = n;
            }
            sql = ptt_sql_open();
        } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
            mic_frame_t frame;
            if (xQueueReceive(s_micq, &frame, pdMS_TO_TICKS(60)) == pdTRUE) {
                memcpy(radio_pcm, frame.pcm, sizeof(frame.pcm));
                samples = NATIVE_FRAME;
                native_audio = true;
                sql = frame.sql_open;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        bool dtmf_allowed = sql && settings_get()->dtmf_enable;
        if (dtmf_allowed && samples > 0) {
            if (native_audio) {
                dtmf_from_16k(radio_pcm, NATIVE_FRAME, dtmf_pcm);
            } else {
                dtmf_from_48k(pcm48, samples, dtmf_pcm);
            }
        }
        if (!dtmf_allowed) {
            if (dtmf_was_allowed) {
                reset_dtmf_command();
            }
        }
        dtmf_was_allowed = dtmf_allowed;

        if (native_audio && samples > 0) {
            memcpy(pcm16, radio_pcm, sizeof(pcm16));
            samples = OPUS_FRAME;
        } else if (!native_audio && samples > 0) {
            size_t pcm16_samples = audio_downsample_48k_to_16k(
                pcm48, (size_t)samples, pcm16);
            samples = (int)pcm16_samples;
        }

        bool phys = ptt_physical_pressed();
        uint64_t now = (uint64_t)(esp_timer_get_time() / 1000);
        bool connected = reflector_ready();
        radio_gate_local_input(&gate, sql || phys, now);
        bool may_send = radio_gate_local_active(&gate, now, connected,
                                                reflector_remote_tx() || ptt_get());
        if (!may_send || samples == 0) {
            atomic_store(&s_local_active, false);
            if (sending && connected) {
                int rc = reflector_flush_audio();
                if (rc < 0) {
                    ESP_LOGW(TAG, "audio flush failed: %d", rc);
                }
            }
            sending = false;
            continue;
        }
        int frame_samples = opus_codec_frame_samples();
        for (int i = samples; i < frame_samples; i++) {
            pcm16[i] = 0;
        }
        int enc = opus_codec_encode(pcm16, frame_samples, opus, sizeof(opus));
        if (enc > 0) {
            if (ptt_get() || reflector_remote_tx() || !reflector_ready()) {
                atomic_store(&s_local_active, false);
                if (sending && reflector_ready()) {
                    int rc = reflector_flush_audio();
                    if (rc < 0) ESP_LOGW(TAG, "audio flush failed: %d", rc);
                }
                sending = false;
                continue;
            }
            int rc = reflector_send_audio(opus, (size_t)enc);
            if (rc < 0) {
                ESP_LOGW(TAG, "audio send failed: %d", rc);
                atomic_store(&s_local_active, false);
            } else {
                sending = true;
                atomic_store(&s_local_active, true);
                atomic_fetch_add(&s_local_frames_sent, 1);
            }
        } else {
            ESP_LOGE(TAG, "Opus encode failed: %d", enc);
            atomic_store(&s_local_active, false);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if (sending && reflector_ready()) {
        int rc = reflector_flush_audio();
        if (rc < 0) {
            ESP_LOGW(TAG, "audio flush failed: %d", rc);
        }
    }
    atomic_store(&s_local_active, false);
    vTaskDelete(NULL);
}

static void rx_task(void *arg)
{
    (void)arg;
    static int16_t pcm16[OPUS_FRAME];
    static int16_t pcm48[960];
    rx_item_t item;
    static int16_t decoded_adpcm[NATIVE_FRAME];
    static uint8_t adpcm[ADPCM_IMA_FRAME_BYTES];
    radio_gate_t gate = {0};
    bool flush_pending = false;

    ESP_LOGI(TAG, "audio RX task started");
    while (s_running) {
        bool connected = reflector_ready();
        if (!connected) {
            radio_gate_reset_remote(&gate);
            rx_ring_clear();
            xQueueReset(s_rxq);
            flush_pending = false;
        }
        if (xQueueReceive(s_rxq, &item, pdMS_TO_TICKS(20)) == pdTRUE &&
            connected) {
            if (item.len == 0) {
                flush_pending = true;
            } else {
                int n = opus_codec_decode(item.data, item.len, pcm16, OPUS_FRAME);
                if (n > 0 && s_running && reflector_ready()) {
                    atomic_fetch_add(&s_remote_frames_decoded, 1);
                    radio_gate_remote_audio(&gate, (uint64_t)(esp_timer_get_time() / 1000));
                    ptt_set(true);
                    apply_gain(pcm16, n);
                    if (s_backend == OSVX_AUDIO_I2S) {
                        audio_upsample_16k_to_48k(pcm16, (size_t)n, pcm48);
                        write_i2s(pcm48, n * 3);
                    } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
                        if (n == (int)NATIVE_FRAME) {
                            size_t encoded = adpcm_ima_encode(
                                pcm16, (size_t)n, adpcm, sizeof(adpcm));
                            size_t decoded = encoded == sizeof(adpcm)
                                ? adpcm_ima_decode(adpcm, encoded,
                                                   decoded_adpcm, NATIVE_FRAME)
                                : 0;
                            if (decoded == NATIVE_FRAME) {
                                rx_ring_push(decoded_adpcm, (int)decoded);
                            } else {
                                ESP_LOGE(TAG, "ADPCM encode/decode failed");
                            }
                        }
                    }
                } else if (n <= 0) {
                    atomic_fetch_add(&s_remote_decode_errors, 1);
                    ESP_LOGW(TAG, "Opus decode failed: %d", n);
                }
            }
        }

        if (flush_pending && rx_ring_empty() && uxQueueMessagesWaiting(s_rxq) == 0) {
            int rc = reflector_audio_flushed();
            if (rc < 0) {
                ESP_LOGW(TAG, "audio flush acknowledgement failed: %d", rc);
            }
            flush_pending = false;
        }
        uint64_t now = (uint64_t)(esp_timer_get_time() / 1000);
        bool remote = radio_gate_remote_active(&gate, now, reflector_ready());
        if (!remote) {
            ptt_set(false);
        }
        ptt_leds(atomic_load(&s_local_active), remote);
    }
    ptt_set(false);
    ptt_leds(false, false);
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
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(I2S_RATE),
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
    err = dac_oneshot_output_voltage(s_dac, 128);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DAC output init: %s", esp_err_to_name(err));
        return err;
    }
    s_dac_ready = true;
    ESP_LOGI(TAG, "DAC GPIO%d, direct 8-bit writes at %d Hz",
             s_board->dac_out, NATIVE_RATE);
    return ESP_OK;
}

static esp_err_t init_adc_bias(void)
{
    if (s_board->adc_bias_out < 0) {
        return ESP_OK;
    }
    if (s_board->adc_bias_out != 25 && s_board->adc_bias_out != 26) {
        ESP_LOGE(TAG, "GPIO%d is not a DAC pin for ADC bias",
                 s_board->adc_bias_out);
        return ESP_ERR_INVALID_ARG;
    }

    dac_oneshot_config_t cfg = {
        .chan_id = (s_board->adc_bias_out == 26) ? DAC_CHAN_1 : DAC_CHAN_0,
    };
    esp_err_t err = dac_oneshot_new_channel(&cfg, &s_adc_bias_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC bias DAC init: %s", esp_err_to_name(err));
        return err;
    }

    int mv = s_board->adc_bias_mv;
    if (mv > 3300) mv = 3300;
    uint8_t level = (uint8_t)((mv * 255 + 1650) / 3300);
    err = dac_oneshot_output_voltage(s_adc_bias_dac, level);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC bias output failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "ADC bias GPIO%d set to %d mV",
             s_board->adc_bias_out, mv);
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
    voice_filters_init();

    esp_err_t err = opus_codec_init(OPUS_RATE);
    if (err != ESP_OK) {
        return err;
    }

    if (s_backend == OSVX_AUDIO_I2S) {
        err = init_i2s();
    } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
        err = init_dac();
        if (err == ESP_OK) {
            err = init_adc_bias();
        }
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
     * delayed by the 16 kHz sample loop. */
    if (s_backend == OSVX_AUDIO_DAC_ADC) {
        if (xTaskCreatePinnedToCore(io_task, "audio_io", 4096, NULL, 9,
                                    &s_io_task, 1) != pdPASS) {
            s_running = false;
            return ESP_ERR_NO_MEM;
        }
    }
    if (xTaskCreatePinnedToCore(tx_task, "audio_tx", 24576, NULL, 7,
                                &s_tx_task, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(rx_task, "audio_rx", 16384, NULL, 7,
                                &s_rx_task, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_stop(void)
{
    s_running = false;
    ptt_set(false);
    vTaskDelay(pdMS_TO_TICKS(100));
    if (s_i2s_tx) {
        i2s_channel_disable(s_i2s_tx);
    }
    if (s_i2s_rx) {
        i2s_channel_disable(s_i2s_rx);
    }
    s_adc_ready = false;
}

bool audio_local_sending(void)
{
    return atomic_load(&s_local_active);
}

uint32_t audio_local_frames_sent(void)
{
    return atomic_load(&s_local_frames_sent);
}

uint32_t audio_remote_packets_received(void)
{
    return atomic_load(&s_remote_packets_received);
}

uint32_t audio_remote_frames_decoded(void)
{
    return atomic_load(&s_remote_frames_decoded);
}

uint32_t audio_remote_decode_errors(void)
{
    return atomic_load(&s_remote_decode_errors);
}
