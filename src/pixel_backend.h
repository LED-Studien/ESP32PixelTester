#pragma once

// Schnittstelle für Ausgabe-Backends. Ein Backend bekommt fertig
// angeordnete Bytes (Leitungsreihenfolge) und gibt sie auf der Hardware aus.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "pixel_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pixel_backend pixel_backend_t;

struct pixel_backend {
    // Sendet len Bytes und wartet, bis der Frame inkl. Reset/Latch fertig ist.
    esp_err_t (*show)(pixel_backend_t *self, const uint8_t *data, size_t len);
    void      (*del)(pixel_backend_t *self);
};

// Eindraht-Protokolle über RMT. dma = true: mit DMA, falls der Chip es kann
// (für lange Stränge; auf dem S3 hat nur ein Kanal DMA). dma = false: kleiner
// Kanal ohne DMA, z. B. für die Board-LED.
esp_err_t pixel_backend_onewire_rmt_new(int gpio, const pixel_onewire_timing_t *timing,
                                        uint32_t resolution_hz, bool dma,
                                        pixel_backend_t **out);

#ifdef __cplusplus
}
#endif
