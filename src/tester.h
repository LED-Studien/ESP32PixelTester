#pragma once

// Tester: Konfiguration (IC-Typ, Modus, Pixelanzahl, Testmodus) und
// Testmuster. Läuft als eigener Task auf Kern 1.
//
// Änderungen (Webseite/API oder BOOT-Taste) werden im NVS gespeichert und
// vom Tester-Task übernommen: das laufende Testmuster bricht sofort ab.

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "pixel_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TEST_SEQUENCE,   // Ablauf: je nach IC-Modus (siehe tester.c)
    TEST_COLORS,     // Farbwechsel R/G/B/W
    TEST_CHASE,      // Lauflicht
    TEST_WALK,       // Farbmuster R-G-B-W in Blöcken, wandert (Geschwindigkeit einstellbar)
    TEST_RAINBOW,    // Regenbogen (endlos)
    TEST_WHITE,      // Weiß-Lauflicht: Segment 1, 2, 3 nacheinander (IC-Modus W)
    TEST_MODE_COUNT
} test_mode_t;

typedef struct {
    const pixel_protocol_t *protocol;   // IC-Typ
    pixel_mode_t            mode;       // RGB / RGBW / W
    uint16_t                pixel_count;
    test_mode_t             test_mode;
    // Geschwindigkeit von Farbwechsel/Farbmuster wandernd/Weiß-Lauflicht in 1/10 Hz
    // (TEST_SPEED_MIN_X10 .. TEST_SPEED_MAX_X10, Raster TEST_SPEED_STEP_X10)
    uint8_t                 speed_x10;
    // Helligkeit in Prozent (TEST_BRIGHTNESS_MIN .. MAX, Raster TEST_BRIGHTNESS_STEP)
    uint8_t                 brightness;
    // Farbreihenfolge auf der Leitung, z. B. "GRB" oder "WRGB";
    // leer = Standard des ICs (pixel_protocol_t.order)
    char                    order[5];
} tester_config_t;

// Prüft eine Farbreihenfolge: Anordnung von "RGB" (3 Kanäle) bzw. "RGBW"
// (4 Kanäle) passend zum IC-Modus, jeder Buchstabe genau einmal
bool tester_order_valid(const char *order, pixel_mode_t mode);

// Prüft eine Geschwindigkeit in 1/10 Hz (Bereich und 0,5-Hz-Raster)
bool tester_speed_valid(uint32_t speed_x10);

// Prüft eine Helligkeit in Prozent (Bereich und Raster)
bool tester_brightness_valid(uint32_t percent);

const char *test_mode_id(test_mode_t m);      // z. B. "walk" (für API/NVS)
const char *test_mode_label(test_mode_t m);   // z. B. "Farbmuster wandernd"
bool        test_mode_from_id(const char *id, test_mode_t *m);

// Ist der Testmodus im IC-Modus sinnvoll? (z. B. Regenbogen nicht bei W)
bool        test_mode_supports(test_mode_t t, pixel_mode_t mode);
// Bitmaske der IC-Modi (PIXEL_MODE_BIT), in denen der Testmodus läuft
uint32_t    test_mode_pixel_modes(test_mode_t t);

// Lädt die Konfiguration aus dem NVS und startet den Tester-Task
esp_err_t tester_start(void);

// Aktuelle (bzw. gerade angeforderte) Konfiguration
void tester_get_config(tester_config_t *cfg);

// Farbreihenfolge auf der Leitung, z. B. "RGBW"
const char *tester_order(void);

// Prüft, speichert und übernimmt eine neue Konfiguration.
// ESP_ERR_INVALID_ARG bei ungültigen Werten. Beendet eine laufende Funktion
// (z. B. Pixel suchen).
esp_err_t tester_set_config(const tester_config_t *cfg);

// ---------------------------------------------------------------------------
// Funktionen
// ---------------------------------------------------------------------------

// Es läuft höchstens eine Funktion; der Testmodus pausiert so lange. Eine
// Funktion endet mit Wert 0, beim Speichern einer Konfiguration, beim
// IC-Wechsel per BOOT-Taste, beim Start einer anderen Funktion oder nach
// FUNC_TIMEOUT_S ohne Änderung (falls Webseite/App einfach geschlossen wird).

typedef enum {
    TESTER_FUNC_NONE = 0,
    TESTER_FUNC_LOCATE,      // Pixel-Anzahl ermitteln
    TESTER_FUNC_ORDER,       // Farbreihenfolge ermitteln
} tester_func_t;

typedef struct {
    tester_func_t func;      // laufende Funktion
    uint32_t      value;     // Pixel (LOCATE) bzw. Kanal (ORDER), ab 1
} tester_func_state_t;

// Pixel-Anzahl ermitteln: nur Pixel Nummer pixel (1 … PIXEL_MAX_COUNT)
// leuchtet weiß, alle anderen sind aus. Unabhängig von der eingestellten
// Pixel-Anzahl wird der ganze Bereich bis PIXEL_MAX_COUNT ausgegeben,
// damit auch längere Streifen erfasst werden. pixel = 0 beendet.
esp_err_t tester_locate(uint32_t pixel);

// Farbreihenfolge ermitteln: an den ersten ORDER_PIXELS Pixeln leuchtet nur
// der channel-te Kanal auf der Leitung (1 = erstes Byte je Pixel), egal wie
// die Farbreihenfolge eingestellt ist. channel = 0 beendet.
// ESP_ERR_INVALID_ARG: Kanal > Kanäle des IC-Modus,
// ESP_ERR_INVALID_STATE: im IC-Modus W (weiße Streifen) nicht sinnvoll.
esp_err_t tester_order_channel(uint32_t channel);

// Laufende Funktion beenden
void      tester_func_stop(void);

void      tester_func_get(tester_func_state_t *st);

#ifdef __cplusplus
}
#endif
