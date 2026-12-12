#include "pixel_protocol.h"

#include <strings.h>

const pixel_protocol_t pixel_protocols[] = {
    {
        // WS2811 Fast-Mode (800 kHz), Datenblatt: T0H 250, T0L 1000,
        // T1H 600, T1L 650 ns (+-150 ns), Reset >= 50 µs (neuere Chargen 280 µs)
        .name     = "WS2811",
        .bus      = PIXEL_BUS_ONEWIRE,
        // W: weiße Streifen, die 3 Kanäle steuern 3 weiße Segmente hintereinander
        .order    = { [PIXEL_MODE_RGB] = "RGB", [PIXEL_MODE_W] = "RGB" },
        .onewire  = { .t0h_ns = 250, .t0l_ns = 1000,
                      .t1h_ns = 600, .t1l_ns = 650, .reset_us = 300 },
    },
    {
        // WS2814 RGBW, Datenblatt WorldSemi/Superlighting V1.4 (2022-07-26):
        // T0H 220–380 ns, T1H 580–1000 ns, T0L 580–1000 ns, T1L 580–1000 ns,
        // T0H+T0L und T1H+T1L >= 1,25 µs, Reset > 280 µs.
        // Datenreihenfolge laut Datenblatt RGBW, MSB zuerst (Strips können abweichen).
        // Gewählt jeweils mit Abstand zu den Grenzen: Bit "0" = 1,25 µs, Bit "1" = 1,35 µs.
        .name     = "WS2814",
        .bus      = PIXEL_BUS_ONEWIRE,
        .order    = { [PIXEL_MODE_RGBW] = "RGBW" },
        .onewire  = { .t0h_ns = 300, .t0l_ns = 950,
                      .t1h_ns = 750, .t1l_ns = 600, .reset_us = 350 },
    },
};

const size_t pixel_protocol_count = sizeof(pixel_protocols) / sizeof(pixel_protocols[0]);

const pixel_protocol_t *pixel_protocol_find(const char *name)
{
    if (!name) {
        return NULL;
    }
    for (size_t i = 0; i < pixel_protocol_count; i++) {
        if (strcasecmp(pixel_protocols[i].name, name) == 0) {
            return &pixel_protocols[i];
        }
    }
    return NULL;
}

int pixel_protocol_index(const pixel_protocol_t *p)
{
    if (p < pixel_protocols || p >= pixel_protocols + pixel_protocol_count) {
        return -1;
    }
    return (int)(p - pixel_protocols);
}

bool pixel_protocol_supports(const pixel_protocol_t *p, pixel_mode_t mode)
{
    return p && mode < PIXEL_MODE_COUNT && p->order[mode] != NULL;
}

pixel_mode_t pixel_protocol_default_mode(const pixel_protocol_t *p)
{
    for (int m = 0; m < PIXEL_MODE_COUNT; m++) {
        if (pixel_protocol_supports(p, (pixel_mode_t)m)) {
            return (pixel_mode_t)m;
        }
    }
    return PIXEL_MODE_RGB;
}

static const struct {
    const char *name;
    uint8_t     channels;
} s_modes[PIXEL_MODE_COUNT] = {
    [PIXEL_MODE_RGB]  = { "RGB",  3 },
    [PIXEL_MODE_RGBW] = { "RGBW", 4 },
    [PIXEL_MODE_W]    = { "W",    3 },
};

const char *pixel_mode_name(pixel_mode_t mode)
{
    return mode < PIXEL_MODE_COUNT ? s_modes[mode].name : "";
}

bool pixel_mode_from_name(const char *name, pixel_mode_t *mode)
{
    if (!name) {
        return false;
    }
    for (int m = 0; m < PIXEL_MODE_COUNT; m++) {
        if (strcasecmp(name, s_modes[m].name) == 0) {
            *mode = (pixel_mode_t)m;
            return true;
        }
    }
    return false;
}

uint8_t pixel_mode_channels(pixel_mode_t mode)
{
    return mode < PIXEL_MODE_COUNT ? s_modes[mode].channels : 3;
}
