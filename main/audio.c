/*
 * OpenSVX - audio engine
 *
 * Two hardware backends:
 *   I2S      external codec at 48 kHz (esp32dr and similar boards)
 *   DAC/ADC  built-in 8-bit DAC + ADC (kv4p HT), sampled at 16 kHz
 *
 * Both backends exchange 20 ms Opus frames at 16 kHz. The KV4P ADC and DAC
 * paths use PCM directly.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>

#include "driver/dac_continuous.h"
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
#include "audio_dsp.h"
#include "audio_resample.h"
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
#define RXQ_DEPTH       32
#define RXQ_MAX         512
#define DTMF_COMMAND_TIMEOUT_US (5000000LL)
#define DTMF_COMMAND_MAX_DIGITS 10

/* DAC/ADC backend timing: 16 samples per 1 ms FreeRTOS tick. */
#define IO_PER_TICK     (NATIVE_RATE / 1000)
#define RX_RING         (NATIVE_FRAME * 16)

typedef struct {
    uint16_t len;
    uint16_t sequence;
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
static dac_continuous_handle_t s_dac;
static dac_oneshot_handle_t s_adc_bias_dac;
static bool s_adc_ready;
static bool s_dac_enabled;

static QueueHandle_t s_rxq;
static QueueHandle_t s_micq;
static TaskHandle_t  s_tx_task;
static TaskHandle_t  s_rx_task;
static TaskHandle_t  s_io_task;
static TaskHandle_t  s_dac_task;
static atomic_bool s_running;
static atomic_uint s_workers_alive;
static bool s_i2s_enabled;

/* Decoded 16 kHz audio waiting for the DAC, written by the RX task and read by
 * the DAC task. Guarded by a spinlock because both run on different cores. */
static int16_t s_rxring[RX_RING];
static volatile int s_rx_head;
static volatile int s_rx_tail;
static portMUX_TYPE s_ring_lock = portMUX_INITIALIZER_UNLOCKED;

static atomic_bool s_local_active;
static atomic_uint s_local_frames_sent;
static atomic_uint s_local_frames_dropped;
static atomic_uint s_local_send_errors;
static atomic_uint s_local_encode_errors;
static atomic_uint s_local_audio_peak;
static atomic_uint s_local_audio_avg_abs;
static atomic_uint s_adc_read_errors;
static atomic_uint s_remote_packets_received;
static atomic_uint s_remote_packets_dropped;
static atomic_uint s_remote_frames_decoded;
static atomic_uint s_remote_decode_errors;
static atomic_uint s_playback_samples_dropped;

/* DTMF command buffer */
static char s_dtmf[12];
static int  s_dtmf_len;
static bool s_dtmf_armed;
static int64_t s_dtmf_last_us;

static audio_dsp_t s_capture_dsp;
static audio_dsp_t s_playback_dsp;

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

static uint8_t dac_encode_sample(int16_t sample)
{
    int v = (sample >> 8) + 128;
    /* TPDF dither between 8-bit DAC codes avoids periodic quantization
     * distortion on low-level voice and keeps the output natural. */
    static uint32_t dither_seed = 0x92d68ca2;
    dither_seed = dither_seed * 1664525u + 1013904223u;
    uint32_t r1 = dither_seed;
    dither_seed = dither_seed * 1664525u + 1013904223u;
    uint32_t r2 = dither_seed;
    int dither = (int)(r1 & 1u) - (int)(r2 & 1u);
    v += dither;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

/* Keep playback close to real time if the DAC consumer falls behind. */
static void rx_ring_push(const int16_t *pcm, int n)
{
    uint32_t dropped = 0;
    taskENTER_CRITICAL(&s_ring_lock);
    for (int i = 0; i < n; i++) {
        int next = (s_rx_head + 1) % RX_RING;
        if (next == s_rx_tail) {
            s_rx_tail = (s_rx_tail + 1) % RX_RING;
            dropped++;
        }
        s_rxring[s_rx_head] = pcm[i];
        s_rx_head = next;
    }
    taskEXIT_CRITICAL(&s_ring_lock);
    if (dropped > 0) {
        atomic_fetch_add(&s_playback_samples_dropped, dropped);
    }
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

void audio_play_opus(const uint8_t *data, size_t len,
                     uint16_t sequence, void *arg)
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
    item.sequence = sequence;
    if (len > 0) {
        memcpy(item.data, data, len);
    }
    if (xQueueSend(s_rxq, &item, 0) != pdTRUE) {
        rx_item_t drop;
        if (xQueueReceive(s_rxq, &drop, 0) == pdTRUE) {
            atomic_fetch_add(&s_remote_packets_dropped, 1);
        }
        if (xQueueSend(s_rxq, &item, 0) != pdTRUE) {
            atomic_fetch_add(&s_remote_packets_dropped, 1);
        }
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

/* Capture the radio input at 16 kHz. DAC playback is clocked independently by
 * the continuous-mode DMA engine. */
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
            if (s_adc_ready) {
                int raw = 0;
                if (adc_oneshot_read(s_adc, s_adc_ch, &raw) == ESP_OK) {
                    if (adc_error) {
                        ESP_LOGI(TAG, "ADC sampling recovered");
                        adc_error = false;
                    }
                    mic_sql_open |= ptt_sql_open();
                    mic[mic_len++] = audio_dsp_process_adc(&s_capture_dsp, raw);
                    if (mic_len == NATIVE_FRAME) {
                        mic_frame_t frame = { .sql_open = mic_sql_open };
                        memcpy(frame.pcm, mic, sizeof(frame.pcm));
                        if (xQueueSend(s_micq, &frame, 0) != pdTRUE) {
                            mic_frame_t drop;
                            if (xQueueReceive(s_micq, &drop, 0) == pdTRUE) {
                                atomic_fetch_add(&s_local_frames_dropped, 1);
                            }
                            if (xQueueSend(s_micq, &frame, 0) != pdTRUE) {
                                atomic_fetch_add(&s_local_frames_dropped, 1);
                            }
                        }
                        mic_len = 0;
                        mic_sql_open = false;
                    }
                } else if (!adc_error) {
                    ESP_LOGE(TAG, "ADC sample failed");
                    adc_error = true;
                    atomic_fetch_add(&s_adc_read_errors, 1);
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
    atomic_fetch_sub(&s_workers_alive, 1);
    vTaskDelete(NULL);
}

static void dac_task(void *arg)
{
    (void)arg;
    uint8_t samples[160];
    ESP_LOGI(TAG, "DAC DMA playback task started (%d Hz)", NATIVE_RATE);
    while (s_running) {
        for (size_t i = 0; i < sizeof(samples); i++) {
            int16_t pcm = 0;
            rx_ring_pop(&pcm);
            samples[i] = dac_encode_sample(pcm);
        }
        size_t written = 0;
        esp_err_t err = dac_continuous_write(s_dac, samples, sizeof(samples),
                                             &written, 100);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "DAC DMA write failed: %s", esp_err_to_name(err));
        } else if (written != sizeof(samples)) {
            ESP_LOGW(TAG, "DAC DMA short write: %u/%u",
                     (unsigned)written, (unsigned)sizeof(samples));
        }
    }
    atomic_fetch_sub(&s_workers_alive, 1);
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
        if ((sql || phys) && !ptt_get() && !reflector_remote_tx()) {
            reflector_note_activity();
        }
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
        uint32_t peak = 0;
        uint64_t sum_abs = 0;
        for (int i = 0; i < frame_samples; i++) {
            int32_t sample = pcm16[i];
            uint32_t magnitude = (uint32_t)(sample < 0 ? -sample : sample);
            if (magnitude > peak) {
                peak = magnitude;
            }
            sum_abs += magnitude;
        }
        atomic_store(&s_local_audio_peak, peak);
        atomic_store(&s_local_audio_avg_abs,
                     (uint32_t)((sum_abs + (uint32_t)frame_samples / 2) /
                                (uint32_t)frame_samples));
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
                atomic_fetch_add(&s_local_send_errors, 1);
                atomic_store(&s_local_active, false);
            } else {
                sending = true;
                atomic_store(&s_local_active, true);
                atomic_fetch_add(&s_local_frames_sent, 1);
            }
        } else {
            ESP_LOGE(TAG, "Opus encode failed: %d", enc);
            atomic_fetch_add(&s_local_encode_errors, 1);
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
    atomic_fetch_sub(&s_workers_alive, 1);
    vTaskDelete(NULL);
}

static void rx_task(void *arg)
{
    (void)arg;
    static int16_t pcm16[OPUS_FRAME];
    static int16_t pcm48[960];
    rx_item_t item;
    radio_gate_t gate = {0};
    bool flush_pending = false;
    bool have_sequence = false;
    uint16_t last_sequence = 0;

    ESP_LOGI(TAG, "audio RX task started");
    while (s_running) {
        bool connected = reflector_ready();
        if (!connected) {
            radio_gate_reset_remote(&gate);
            rx_ring_clear();
            xQueueReset(s_rxq);
            flush_pending = false;
            have_sequence = false;
            audio_dsp_reset_playback(&s_playback_dsp);
        }
        if (xQueueReceive(s_rxq, &item, pdMS_TO_TICKS(20)) == pdTRUE &&
            connected) {
            if (item.len == 0) {
                flush_pending = true;
            } else {
                if (have_sequence) {
                    uint16_t delta = (uint16_t)(item.sequence - last_sequence);
                    if (delta == 0) {
                        continue;
                    }
                    if (delta >= 0x8000) {
                        continue;
                    }
                    if (delta > 1 && delta < 8) {
                        for (uint16_t i = 1; i < delta; i++) {
                            int n = opus_codec_decode(NULL, 0, pcm16, OPUS_FRAME);
                            if (n > 0) {
                                ptt_set(true);
                                radio_gate_remote_audio(
                                    &gate, (uint64_t)(esp_timer_get_time() / 1000));
                                audio_dsp_process_playback(
                                    &s_playback_dsp, pcm16, n,
                                    settings_get()->volume);
                                if (s_backend == OSVX_AUDIO_DAC_ADC) {
                                    rx_ring_push(pcm16, n);
                                } else if (s_backend == OSVX_AUDIO_I2S) {
                                    audio_upsample_16k_to_48k(
                                        pcm16, (size_t)n, pcm48);
                                    write_i2s(pcm48, n * 3);
                                }
                                atomic_fetch_add(&s_remote_frames_decoded, 1);
                            }
                        }
                    }
                }
                have_sequence = true;
                last_sequence = item.sequence;
                int n = opus_codec_decode(item.data, item.len, pcm16, OPUS_FRAME);
                if (n > 0 && s_running && reflector_ready()) {
                    atomic_fetch_add(&s_remote_frames_decoded, 1);
                    radio_gate_remote_audio(&gate, (uint64_t)(esp_timer_get_time() / 1000));
                    ptt_set(true);
                    audio_dsp_process_playback(&s_playback_dsp, pcm16, n,
                                               settings_get()->volume);
                    if (s_backend == OSVX_AUDIO_I2S) {
                        audio_upsample_16k_to_48k(pcm16, (size_t)n, pcm48);
                        write_i2s(pcm48, n * 3);
                    } else if (s_backend == OSVX_AUDIO_DAC_ADC) {
                        rx_ring_push(pcm16, n);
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
            audio_dsp_reset_playback(&s_playback_dsp);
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
    atomic_fetch_sub(&s_workers_alive, 1);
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
    s_i2s_enabled = true;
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

    dac_continuous_config_t cfg = {
        .chan_mask = (s_board->dac_out == 26)
                         ? DAC_CHANNEL_MASK_CH1 : DAC_CHANNEL_MASK_CH0,
        .desc_num = 4,
        .buf_size = 320,
        .freq_hz = NATIVE_RATE,
        .offset = 0,
        .clk_src = DAC_DIGI_CLK_SRC_APLL,
        .chan_mode = DAC_CHANNEL_MODE_SIMUL,
    };
    esp_err_t err = dac_continuous_new_channels(&cfg, &s_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DAC init: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "DAC GPIO%d, continuous DMA at %d Hz",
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

static BaseType_t create_audio_task(TaskFunction_t entry, const char *name,
                                    uint32_t stack_size, UBaseType_t priority,
                                    TaskHandle_t *task, BaseType_t core)
{
    atomic_fetch_add(&s_workers_alive, 1);
    BaseType_t result = xTaskCreatePinnedToCore(entry, name, stack_size, NULL,
                                                priority, task, core);
    if (result != pdPASS) {
        atomic_fetch_sub(&s_workers_alive, 1);
    }
    return result;
}

static void wait_for_audio_tasks(void)
{
    for (int i = 0; i < 200 && atomic_load(&s_workers_alive) != 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void suspend_i2s(void)
{
    if (!s_i2s_enabled) {
        return;
    }
    if (s_i2s_tx != NULL) {
        i2s_channel_disable(s_i2s_tx);
    }
    if (s_i2s_rx != NULL) {
        i2s_channel_disable(s_i2s_rx);
    }
    s_i2s_enabled = false;
}

static void suspend_dac(void)
{
    if (!s_dac_enabled) {
        return;
    }
    esp_err_t err = dac_continuous_disable(s_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot disable DAC DMA: %s", esp_err_to_name(err));
        return;
    }
    s_dac_enabled = false;
}

static esp_err_t resume_i2s(void)
{
    if (s_backend != OSVX_AUDIO_I2S || s_i2s_enabled) {
        return ESP_OK;
    }
    esp_err_t err = i2s_channel_enable(s_i2s_tx);
    if (err != ESP_OK) {
        return err;
    }
    err = i2s_channel_enable(s_i2s_rx);
    if (err != ESP_OK) {
        i2s_channel_disable(s_i2s_tx);
        return err;
    }
    s_i2s_enabled = true;
    return ESP_OK;
}

esp_err_t audio_init(const osvx_board_t *board)
{
    if (board == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    s_board = board;
    s_backend = board->audio;

    if (s_rxq == NULL) {
        s_rxq = xQueueCreate(RXQ_DEPTH, sizeof(rx_item_t));
        if (s_rxq == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    dtmf_init(on_dtmf, NULL);
    audio_dsp_init(&s_capture_dsp, NATIVE_RATE);
    audio_dsp_init(&s_playback_dsp, NATIVE_RATE);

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
    if (atomic_load(&s_running)) {
        return ESP_OK;
    }
    if (atomic_load(&s_workers_alive) != 0 || s_rxq == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = resume_i2s();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot resume I2S: %s", esp_err_to_name(err));
        return err;
    }
    if (s_micq == NULL) {
        s_micq = xQueueCreate(4, sizeof(mic_frame_t));
        if (s_micq == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    xQueueReset(s_rxq);
    xQueueReset(s_micq);
    rx_ring_clear();
    if (s_backend == OSVX_AUDIO_DAC_ADC) {
        err = dac_continuous_enable(s_dac);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "cannot enable DAC DMA: %s", esp_err_to_name(err));
            return err;
        }
        s_dac_enabled = true;
    }
    atomic_store(&s_running, true);
    /* The I/O task must own CPU1 so the network stack on CPU0 is never
     * delayed by the 16 kHz sample loop. */
    if (s_backend == OSVX_AUDIO_DAC_ADC) {
        if (create_audio_task(io_task, "audio_io", 4096, 9,
                              &s_io_task, 1) != pdPASS) {
            goto task_creation_failed;
        }
        if (create_audio_task(dac_task, "audio_dac", 4096, 8,
                              &s_dac_task, 1) != pdPASS) {
            goto task_creation_failed;
        }
    }
    if (create_audio_task(tx_task, "audio_tx", 24576, 7,
                          &s_tx_task, 0) != pdPASS) {
        goto task_creation_failed;
    }
    if (create_audio_task(rx_task, "audio_rx", 16384, 7,
                          &s_rx_task, 0) != pdPASS) {
        goto task_creation_failed;
    }
    return ESP_OK;

task_creation_failed:
    atomic_store(&s_running, false);
    wait_for_audio_tasks();
    if (atomic_load(&s_workers_alive) == 0) {
        suspend_i2s();
        suspend_dac();
    } else {
        ESP_LOGE(TAG, "audio worker did not stop after startup failure");
    }
    return ESP_ERR_NO_MEM;
}

void audio_stop(void)
{
    atomic_store(&s_running, false);
    ptt_set(false);
    wait_for_audio_tasks();
    if (atomic_load(&s_workers_alive) != 0) {
        ESP_LOGE(TAG, "audio workers did not stop; leaving hardware enabled");
        return;
    }
    suspend_i2s();
    suspend_dac();
}

bool audio_local_sending(void)
{
    return atomic_load(&s_local_active);
}

void audio_get_stats(audio_stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    stats->local_frames_sent = atomic_load(&s_local_frames_sent);
    stats->local_frames_dropped = atomic_load(&s_local_frames_dropped);
    stats->local_send_errors = atomic_load(&s_local_send_errors);
    stats->local_encode_errors = atomic_load(&s_local_encode_errors);
    stats->local_audio_peak = atomic_load(&s_local_audio_peak);
    stats->local_audio_avg_abs = atomic_load(&s_local_audio_avg_abs);
    stats->adc_read_errors = atomic_load(&s_adc_read_errors);
    stats->remote_packets_received = atomic_load(&s_remote_packets_received);
    stats->remote_packets_dropped = atomic_load(&s_remote_packets_dropped);
    stats->remote_frames_decoded = atomic_load(&s_remote_frames_decoded);
    stats->remote_decode_errors = atomic_load(&s_remote_decode_errors);
    stats->playback_samples_dropped =
        atomic_load(&s_playback_samples_dropped);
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
