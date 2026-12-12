// Backend für Eindraht-Pixelprotokolle (WS2811, WS2814 …) über RMT.
//
// Ein eigener Encoder setzt die Bytes per Bytes-Encoder in RMT-Symbole um
// und hängt per Copy-Encoder ein Reset-Symbol an. Mit DMA (ESP32-S3: nur
// TX-Kanal 3) streamt der Treiber die Symbole blockweise, es muss kein
// vollständig kodierter Frame im RAM liegen.

#include "pixel_backend.h"

#include <stdlib.h>

#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_check.h"
#include "esp_log.h"
#include "soc/soc_caps.h"

static const char *TAG = "pixel_rmt";

#if SOC_RMT_SUPPORT_DMA
#define RMT_HAS_DMA      true
#define RMT_DMA_SYMBOLS  1024   // DMA-Puffer: 1024 Symbole = 4 kB
#else
#define RMT_HAS_DMA      false
#define RMT_DMA_SYMBOLS  SOC_RMT_MEM_WORDS_PER_CHANNEL
#endif

#define RMT_MAX_TICKS 0x7FFF    // max. Dauer einer Symbolhälfte (15 Bit)

// ---------------------------------------------------------------------------
// Encoder
// ---------------------------------------------------------------------------

typedef struct {
    rmt_encoder_t      base;
    rmt_encoder_t     *bytes_encoder;
    rmt_encoder_t     *copy_encoder;
    int                state;
    rmt_symbol_word_t  reset_code;
} onewire_encoder_t;

static size_t onewire_encode(rmt_encoder_t *encoder, rmt_channel_handle_t channel,
                             const void *data, size_t data_size,
                             rmt_encode_state_t *ret_state)
{
    onewire_encoder_t *enc = __containerof(encoder, onewire_encoder_t, base);
    rmt_encode_state_t session_state = RMT_ENCODING_RESET;
    rmt_encode_state_t state = RMT_ENCODING_RESET;
    size_t encoded = 0;

    switch (enc->state) {
    case 0: // Pixeldaten
        encoded += enc->bytes_encoder->encode(enc->bytes_encoder, channel,
                                              data, data_size, &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) {
            enc->state = 1;
        }
        if (session_state & RMT_ENCODING_MEM_FULL) {
            state |= RMT_ENCODING_MEM_FULL;
            goto out;
        }
        /* fall through */
    case 1: // Reset/Latch
        encoded += enc->copy_encoder->encode(enc->copy_encoder, channel,
                                             &enc->reset_code, sizeof(enc->reset_code),
                                             &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) {
            enc->state = RMT_ENCODING_RESET;
            state |= RMT_ENCODING_COMPLETE;
        }
        if (session_state & RMT_ENCODING_MEM_FULL) {
            state |= RMT_ENCODING_MEM_FULL;
            goto out;
        }
        break;
    }
out:
    *ret_state = state;
    return encoded;
}

static esp_err_t onewire_encoder_del(rmt_encoder_t *encoder)
{
    onewire_encoder_t *enc = __containerof(encoder, onewire_encoder_t, base);
    rmt_del_encoder(enc->bytes_encoder);
    rmt_del_encoder(enc->copy_encoder);
    free(enc);
    return ESP_OK;
}

static esp_err_t onewire_encoder_reset(rmt_encoder_t *encoder)
{
    onewire_encoder_t *enc = __containerof(encoder, onewire_encoder_t, base);
    rmt_encoder_reset(enc->bytes_encoder);
    rmt_encoder_reset(enc->copy_encoder);
    enc->state = RMT_ENCODING_RESET;
    return ESP_OK;
}

static uint32_t ns_to_ticks(uint32_t ns, uint32_t resolution_hz)
{
    return (uint32_t)(((uint64_t)ns * resolution_hz + 500000000ULL) / 1000000000ULL);
}

static esp_err_t onewire_encoder_new(const pixel_onewire_timing_t *t, uint32_t res,
                                     rmt_encoder_handle_t *out)
{
    esp_err_t ret = ESP_OK;
    onewire_encoder_t *enc = calloc(1, sizeof(*enc));
    ESP_RETURN_ON_FALSE(enc, ESP_ERR_NO_MEM, TAG, "kein Speicher für Encoder");

    enc->base.encode = onewire_encode;
    enc->base.del    = onewire_encoder_del;
    enc->base.reset  = onewire_encoder_reset;

    rmt_bytes_encoder_config_t bytes_cfg = {
        .bit0 = {
            .level0 = 1, .duration0 = ns_to_ticks(t->t0h_ns, res),
            .level1 = 0, .duration1 = ns_to_ticks(t->t0l_ns, res),
        },
        .bit1 = {
            .level0 = 1, .duration0 = ns_to_ticks(t->t1h_ns, res),
            .level1 = 0, .duration1 = ns_to_ticks(t->t1l_ns, res),
        },
        .flags.msb_first = 1,
    };
    ESP_GOTO_ON_ERROR(rmt_new_bytes_encoder(&bytes_cfg, &enc->bytes_encoder), err, TAG,
                      "Bytes-Encoder");

    rmt_copy_encoder_config_t copy_cfg = {};
    ESP_GOTO_ON_ERROR(rmt_new_copy_encoder(&copy_cfg, &enc->copy_encoder), err, TAG,
                      "Copy-Encoder");

    // Reset: Low-Pegel, auf zwei Symbolhälften verteilt
    uint32_t reset_ticks = (uint32_t)((uint64_t)t->reset_us * res / 1000000ULL);
    uint32_t half = (reset_ticks + 1) / 2;
    ESP_GOTO_ON_FALSE(half <= RMT_MAX_TICKS, ESP_ERR_INVALID_ARG, err, TAG,
                      "reset_us zu lang für diese Auflösung");
    enc->reset_code = (rmt_symbol_word_t) {
        .level0 = 0, .duration0 = half,
        .level1 = 0, .duration1 = half,
    };

    ESP_LOGI(TAG, "Timing @ %lu Hz: T0H=%u T0L=%u T1H=%u T1L=%u Ticks, Reset=%u us",
             (unsigned long)res,
             bytes_cfg.bit0.duration0, bytes_cfg.bit0.duration1,
             bytes_cfg.bit1.duration0, bytes_cfg.bit1.duration1,
             t->reset_us);

    *out = &enc->base;
    return ESP_OK;

err:
    if (enc->bytes_encoder) {
        rmt_del_encoder(enc->bytes_encoder);
    }
    if (enc->copy_encoder) {
        rmt_del_encoder(enc->copy_encoder);
    }
    free(enc);
    return ret;
}

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------

typedef struct {
    pixel_backend_t      base;
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t encoder;
} onewire_rmt_t;

static esp_err_t onewire_rmt_show(pixel_backend_t *self, const uint8_t *data, size_t len)
{
    onewire_rmt_t *b = __containerof(self, onewire_rmt_t, base);
    rmt_transmit_config_t tx = {
        .loop_count = 0,
        .flags.eot_level = 0, // Leitung nach dem Frame auf Low halten
    };
    ESP_RETURN_ON_ERROR(rmt_transmit(b->chan, b->encoder, data, len, &tx), TAG, "Senden");
    // Daten dürfen erst nach Ende der Übertragung wieder geändert werden
    return rmt_tx_wait_all_done(b->chan, 1000);
}

static void onewire_rmt_del(pixel_backend_t *self)
{
    onewire_rmt_t *b = __containerof(self, onewire_rmt_t, base);
    if (b->chan) {
        rmt_tx_wait_all_done(b->chan, -1);
        rmt_disable(b->chan);
        rmt_del_channel(b->chan);
    }
    if (b->encoder) {
        rmt_del_encoder(b->encoder);
    }
    free(b);
}

esp_err_t pixel_backend_onewire_rmt_new(int gpio, const pixel_onewire_timing_t *timing,
                                        uint32_t resolution_hz, bool dma,
                                        pixel_backend_t **out)
{
    esp_err_t ret = ESP_OK;
    dma = dma && RMT_HAS_DMA;   // Chip ohne RMT-DMA: immer ohne
    onewire_rmt_t *b = calloc(1, sizeof(*b));
    ESP_RETURN_ON_FALSE(b, ESP_ERR_NO_MEM, TAG, "kein Speicher");
    b->base.show = onewire_rmt_show;
    b->base.del  = onewire_rmt_del;

    rmt_tx_channel_config_t tx_cfg = {
        .gpio_num          = gpio,
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .resolution_hz     = resolution_hz,
        .mem_block_symbols = dma ? RMT_DMA_SYMBOLS : SOC_RMT_MEM_WORDS_PER_CHANNEL,
        .trans_queue_depth = 2,
        .flags.with_dma    = dma,
    };
    ESP_GOTO_ON_ERROR(rmt_new_tx_channel(&tx_cfg, &b->chan), err, TAG,
                      "RMT-Kanal (DMA=%d) nicht verfügbar", dma);
    ESP_GOTO_ON_ERROR(onewire_encoder_new(timing, resolution_hz, &b->encoder), err, TAG,
                      "Encoder");
    ESP_GOTO_ON_ERROR(rmt_enable(b->chan), err, TAG, "RMT aktivieren");

    *out = &b->base;
    return ESP_OK;

err:
    onewire_rmt_del(&b->base);
    return ret;
}
