#include "pixel_strip.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "pixel_backend.h"

static const char *TAG = "pixel_strip";

#define MAX_CHANNELS 4

struct pixel_strip {
    int                     gpio;
    size_t                  count;
    uint32_t                resolution_hz;
    const pixel_protocol_t *protocol;
    pixel_mode_t            mode;
    pixel_backend_t        *backend;
    uint8_t                 channels;
    char                    order[MAX_CHANNELS + 1];
    uint8_t                 map[MAX_CHANNELS];  // Leitungsposition -> 0=R 1=G 2=B 3=W
    uint8_t                *buf;                // count * channels, Leitungsreihenfolge
};

// Prüft eine Farbreihenfolge wie "GRB" oder "RGBW" und erzeugt die Zuordnung
static esp_err_t parse_order(const char *order, uint8_t channels, uint8_t map[MAX_CHANNELS])
{
    ESP_RETURN_ON_FALSE(order && strlen(order) == channels, ESP_ERR_INVALID_ARG, TAG,
                        "Reihenfolge '%s' passt nicht zu %u Kanälen",
                        order ? order : "(null)", channels);
    uint8_t seen = 0;
    for (uint8_t i = 0; i < channels; i++) {
        uint8_t c;
        switch (toupper((unsigned char)order[i])) {
        case 'R': c = 0; break;
        case 'G': c = 1; break;
        case 'B': c = 2; break;
        case 'W': c = 3; break;
        default:
            ESP_LOGE(TAG, "ungültiges Zeichen in Reihenfolge '%s'", order);
            return ESP_ERR_INVALID_ARG;
        }
        ESP_RETURN_ON_FALSE(!(seen & (1u << c)), ESP_ERR_INVALID_ARG, TAG,
                            "Kanal doppelt in Reihenfolge '%s'", order);
        seen |= 1u << c;
        map[i] = c;
    }
    ESP_RETURN_ON_FALSE(channels == 4 || !(seen & (1u << 3)), ESP_ERR_INVALID_ARG, TAG,
                        "W in Reihenfolge bei RGB-Protokoll");
    return ESP_OK;
}

static esp_err_t backend_new(pixel_strip_handle_t s, const pixel_protocol_t *p,
                             pixel_backend_t **out)
{
    switch (p->bus) {
    case PIXEL_BUS_ONEWIRE:
        return pixel_backend_onewire_rmt_new(s->gpio, &p->onewire, s->resolution_hz,
                                             true, out);
    }
    ESP_LOGE(TAG, "Bus-Art von %s nicht unterstützt", p->name);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t pixel_strip_configure(pixel_strip_handle_t s, const pixel_protocol_t *p,
                                pixel_mode_t mode, const char *order, size_t pixel_count)
{
    ESP_RETURN_ON_FALSE(s && p && pixel_count > 0, ESP_ERR_INVALID_ARG, TAG,
                        "ungültige Konfiguration");
    ESP_RETURN_ON_FALSE(pixel_protocol_supports(p, mode), ESP_ERR_INVALID_ARG, TAG,
                        "%s unterstützt Modus %s nicht", p->name, pixel_mode_name(mode));
    const uint8_t channels = pixel_mode_channels(mode);
    if (!order) {
        order = p->order[mode];
    }
    uint8_t map[MAX_CHANNELS];
    ESP_RETURN_ON_ERROR(parse_order(order, channels, map), TAG, "Reihenfolge");

    // Altes Backend freigeben, bevor das neue den RMT-Kanal (DMA) belegt
    if (s->backend) {
        s->backend->del(s->backend);
        s->backend = NULL;
    }

    uint8_t *buf = realloc(s->buf, pixel_count * channels);
    ESP_RETURN_ON_FALSE(buf, ESP_ERR_NO_MEM, TAG, "kein Speicher für Pixelpuffer");
    s->buf = buf;
    s->count = pixel_count;
    s->channels = channels;
    memset(s->buf, 0, pixel_count * channels);

    ESP_RETURN_ON_ERROR(backend_new(s, p, &s->backend), TAG, "Backend");

    s->protocol = p;
    s->mode     = mode;
    memcpy(s->map, map, sizeof(map));
    for (uint8_t i = 0; i < channels; i++) {
        s->order[i] = (char)toupper((unsigned char)order[i]);
    }
    s->order[channels] = '\0';

    ESP_LOGI(TAG, "%s %s (%s), %u Pixel an GPIO %d, %u Byte Puffer",
             p->name, pixel_mode_name(mode), s->order, (unsigned)s->count, s->gpio,
             (unsigned)(s->count * channels));
    return ESP_OK;
}

esp_err_t pixel_strip_new(const pixel_strip_config_t *cfg, pixel_strip_handle_t *out)
{
    ESP_RETURN_ON_FALSE(cfg && out, ESP_ERR_INVALID_ARG, TAG, "ungültige Konfiguration");
    struct pixel_strip *s = calloc(1, sizeof(*s));
    ESP_RETURN_ON_FALSE(s, ESP_ERR_NO_MEM, TAG, "kein Speicher");
    s->gpio          = cfg->gpio;
    s->resolution_hz = cfg->resolution_hz;

    esp_err_t ret = pixel_strip_configure(s, cfg->protocol, cfg->mode, cfg->order,
                                          cfg->pixel_count);
    if (ret != ESP_OK) {
        pixel_strip_del(s);
        return ret;
    }
    *out = s;
    return ESP_OK;
}

void pixel_strip_del(pixel_strip_handle_t s)
{
    if (!s) {
        return;
    }
    if (s->backend) {
        s->backend->del(s->backend);
    }
    free(s->buf);
    free(s);
}

const pixel_protocol_t *pixel_strip_protocol(pixel_strip_handle_t s) { return s->protocol; }
pixel_mode_t pixel_strip_mode(pixel_strip_handle_t s)                { return s->mode; }
const char  *pixel_strip_order(pixel_strip_handle_t s)               { return s->order; }
size_t       pixel_strip_count(pixel_strip_handle_t s)               { return s->count; }
uint8_t      pixel_strip_channels(pixel_strip_handle_t s)            { return s->channels; }

void pixel_strip_set(pixel_strip_handle_t s, size_t index,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t w)
{
    if (index >= s->count) {
        return;
    }
    const uint8_t v[MAX_CHANNELS] = { r, g, b, w };
    uint8_t *p = &s->buf[index * s->channels];
    for (uint8_t i = 0; i < s->channels; i++) {
        p[i] = v[s->map[i]];
    }
}

void pixel_strip_fill(pixel_strip_handle_t s, uint8_t r, uint8_t g, uint8_t b, uint8_t w)
{
    for (size_t i = 0; i < s->count; i++) {
        pixel_strip_set(s, i, r, g, b, w);
    }
}

void pixel_strip_clear(pixel_strip_handle_t s)
{
    memset(s->buf, 0, s->count * s->channels);
}

esp_err_t pixel_strip_show(pixel_strip_handle_t s)
{
    ESP_RETURN_ON_FALSE(s->backend, ESP_ERR_INVALID_STATE, TAG, "kein Backend");
    return s->backend->show(s->backend, s->buf, s->count * s->channels);
}
