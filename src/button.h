#pragma once

// Taster (z. B. BOOT-Taste, aktiv Low) mit zwei Funktionen:
//  - lang gedrückt (>= long_ms) und vor very_long_ms losgelassen:
//    Meldung "langer Druck" (abholen mit button_take_long_press)
//  - sehr lang gedrückt (>= very_long_ms): Callback wird sofort aufgerufen,
//    der lange Druck zählt dann nicht.

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*button_cb_t)(void);

esp_err_t button_init(int gpio, uint32_t long_ms, uint32_t very_long_ms,
                      button_cb_t very_long_cb);

// true, wenn ein langer Druck erkannt wurde und noch nicht abgeholt ist
bool button_long_press_pending(void);

// Wie oben, setzt die Meldung aber zurück
bool button_take_long_press(void);

#ifdef __cplusplus
}
#endif
