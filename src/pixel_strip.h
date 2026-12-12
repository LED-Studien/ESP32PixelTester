#pragma once

// Pixelstrang: Pixelpuffer + Farbreihenfolge + Ausgabe-Backend.
// IC-Typ, Modus und Pixelanzahl können zur Laufzeit geändert werden
// (pixel_strip_configure).

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "pixel_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pixel_strip *pixel_strip_handle_t;

typedef struct {
    int                     gpio;
    uint32_t                resolution_hz;  // RMT-Auflösung (Eindraht)
    const pixel_protocol_t *protocol;
    pixel_mode_t            mode;
    const char             *order;          // NULL = Standard des Protokolls für den Modus
    size_t                  pixel_count;
} pixel_strip_config_t;

esp_err_t pixel_strip_new(const pixel_strip_config_t *cfg, pixel_strip_handle_t *out);
void      pixel_strip_del(pixel_strip_handle_t s);

// Wechselt IC-Typ, Modus, Farbreihenfolge (NULL = Standard) und Pixelanzahl.
// Der Pixelpuffer wird dabei gelöscht.
esp_err_t pixel_strip_configure(pixel_strip_handle_t s, const pixel_protocol_t *p,
                                pixel_mode_t mode, const char *order, size_t pixel_count);

const pixel_protocol_t *pixel_strip_protocol(pixel_strip_handle_t s);
pixel_mode_t pixel_strip_mode(pixel_strip_handle_t s);
const char  *pixel_strip_order(pixel_strip_handle_t s);
size_t       pixel_strip_count(pixel_strip_handle_t s);
uint8_t      pixel_strip_channels(pixel_strip_handle_t s);

// Setzt ein Pixel im Puffer. w wird im RGB-Modus ignoriert.
void pixel_strip_set(pixel_strip_handle_t s, size_t index,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t w);
void pixel_strip_fill(pixel_strip_handle_t s, uint8_t r, uint8_t g, uint8_t b, uint8_t w);
void pixel_strip_clear(pixel_strip_handle_t s);

// Gibt den Puffer aus und wartet bis zum Ende des Frames
esp_err_t pixel_strip_show(pixel_strip_handle_t s);

#ifdef __cplusplus
}
#endif
