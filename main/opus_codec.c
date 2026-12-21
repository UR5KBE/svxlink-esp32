/*
 * OpenSVX - Opus codec wrapper
 *
 * SvxReflector carries mono Opus packets at 16 kHz in 20 ms frames.
 */
#include <string.h>

#include "esp_log.h"
#include "opus.h"

#include "opensvx.h"
#include "opus_codec.h"

static const char *TAG = OSVX_TAG;

static OpusEncoder *s_enc;
static OpusDecoder *s_dec;
static uint32_t     s_rate;
static int          s_frame;

esp_err_t opus_codec_init(uint32_t sample_rate)
{
    if (s_enc != NULL) {
        return ESP_OK;
    }
    if (sample_rate != 48000 && sample_rate != 24000 &&
        sample_rate != 16000 && sample_rate != 12000 && sample_rate != 8000) {
        return ESP_ERR_INVALID_ARG;
    }

    s_rate = sample_rate;
    s_frame = (int)(sample_rate / 50);   /* 20 ms */

    int err = OPUS_OK;
    s_enc = opus_encoder_create(sample_rate, 1, OPUS_APPLICATION_VOIP, &err);
    if (s_enc == NULL || err != OPUS_OK) {
        ESP_LOGE(TAG, "encoder create failed: %d", err);
        return ESP_FAIL;
    }
    opus_encoder_ctl(s_enc, OPUS_SET_BITRATE(sample_rate == 16000 ? 20000
                                                                  : 24000));
    opus_encoder_ctl(s_enc, OPUS_SET_COMPLEXITY(1));
    opus_encoder_ctl(s_enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(s_enc, OPUS_SET_VBR(1));
    opus_encoder_ctl(s_enc, OPUS_SET_DTX(0));
    opus_encoder_ctl(s_enc, OPUS_SET_INBAND_FEC(0));
    opus_encoder_ctl(s_enc, OPUS_SET_PACKET_LOSS_PERC(10));
    opus_encoder_ctl(s_enc, OPUS_SET_LSB_DEPTH(16));

    s_dec = opus_decoder_create(sample_rate, 1, &err);
    if (s_dec == NULL || err != OPUS_OK) {
        ESP_LOGE(TAG, "decoder create failed: %d", err);
        opus_encoder_destroy(s_enc);
        s_enc = NULL;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Opus ready: %u Hz, %d samples/frame", (unsigned)sample_rate,
             s_frame);
    return ESP_OK;
}

void opus_codec_deinit(void)
{
    if (s_enc) {
        opus_encoder_destroy(s_enc);
        s_enc = NULL;
    }
    if (s_dec) {
        opus_decoder_destroy(s_dec);
        s_dec = NULL;
    }
}

int opus_codec_encode(const int16_t *pcm, int samples, uint8_t *out, size_t out_len)
{
    if (s_enc == NULL || pcm == NULL || out == NULL) {
        return -1;
    }
    if (samples != s_frame) {
        return -1;
    }
    int n = opus_encode(s_enc, pcm, samples, out, (opus_int32)out_len);
    return n;
}

int opus_codec_decode(const uint8_t *in, size_t len, int16_t *pcm, int max_samples)
{
    if (s_dec == NULL || pcm == NULL) {
        return -1;
    }
    int n = opus_decode(s_dec, in, (opus_int32)len, pcm, max_samples, 0);
    return n;
}

uint32_t opus_codec_rate(void)
{
    return s_rate;
}

int opus_codec_frame_samples(void)
{
    return s_frame;
}
