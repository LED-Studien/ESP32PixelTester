#pragma once

// RGB-LED auf dem Board (WS2812/SK6812, GRB) an STATUS_LED_GPIO.
// Eigener kleiner RMT-Kanal ohne DMA, der DMA-Kanal bleibt dem Strang.
// Ist STATUS_LED_GPIO < 0 oder schlägt die Einrichtung fehl, tun die
// Funktionen nichts.

#include <stdint.h>
#include "esp_err.h"

esp_err_t status_led_init(void);

// Farbe setzen (0..255 je Kanal, wird auf STATUS_LED_BRIGHTNESS skaliert).
// Sendet nur bei einer Änderung.
void status_led_set(uint8_t r, uint8_t g, uint8_t b);

void status_led_off(void);
