#pragma once

// Tabelle der unterstützten Pixel-Protokolle (IC-Typen).
//
// Neues Protokoll hinzufügen:
//   1. Eintrag in pixel_protocols[] (pixel_protocol.c) ergänzen und für jeden
//      unterstützten Modus (RGB/RGBW) die Standard-Farbreihenfolge angeben.
//   2. Falls es eine neue Bus-Art ist (z. B. Takt + Daten wie APA102),
//      einen neuen pixel_bus_t-Wert und ein passendes Backend
//      (pixel_backend_*.c) anlegen und in pixel_strip.c zuordnen.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PIXEL_BUS_ONEWIRE,   // Eindraht, selbsttaktend (WS2811, WS2812, WS2814, SK6812 …)
    // später z. B.: PIXEL_BUS_CLOCKED (APA102, SK9822, WS2801 …)
} pixel_bus_t;

// IC-Modus: Kanäle pro Pixel und ihre Bedeutung
typedef enum {
    PIXEL_MODE_RGB  = 0,  // 3 Kanäle: Rot, Grün, Blau
    PIXEL_MODE_RGBW = 1,  // 4 Kanäle: Rot, Grün, Blau, Weiß
    PIXEL_MODE_W    = 2,  // 3 Kanäle, je ein weißes Segment (weiße Pixel-Streifen:
                          // ein IC steuert 3 weiße Pixel hintereinander)
    PIXEL_MODE_COUNT
} pixel_mode_t;

// Bitmaske von Modi, z. B. für Testmodi
#define PIXEL_MODE_BIT(m)   (1u << (m))

// Timing für Eindraht-Protokolle
typedef struct {
    uint16_t t0h_ns, t0l_ns;    // Bit "0": High-/Low-Zeit
    uint16_t t1h_ns, t1l_ns;    // Bit "1": High-/Low-Zeit
    uint16_t reset_us;          // Latch-Pause nach dem Frame
} pixel_onewire_timing_t;

typedef struct {
    const char *name;           // Anzeigename, auch Schlüssel für NVS/API
    pixel_bus_t bus;
    // Standard-Farbreihenfolge je Modus, NULL = Modus nicht unterstützt
    const char *order[PIXEL_MODE_COUNT];
    pixel_onewire_timing_t onewire;
} pixel_protocol_t;

extern const pixel_protocol_t pixel_protocols[];
extern const size_t           pixel_protocol_count;

// Sucht ein Protokoll nach Namen (Groß-/Kleinschreibung egal). NULL wenn unbekannt.
const pixel_protocol_t *pixel_protocol_find(const char *name);

// Index in pixel_protocols[] oder -1
int pixel_protocol_index(const pixel_protocol_t *p);

bool         pixel_protocol_supports(const pixel_protocol_t *p, pixel_mode_t mode);
pixel_mode_t pixel_protocol_default_mode(const pixel_protocol_t *p);

const char *pixel_mode_name(pixel_mode_t mode);              // "RGB" / "RGBW" / "W"
bool        pixel_mode_from_name(const char *name, pixel_mode_t *mode);
uint8_t     pixel_mode_channels(pixel_mode_t mode);          // 3 / 4 / 3

#ifdef __cplusplus
}
#endif
