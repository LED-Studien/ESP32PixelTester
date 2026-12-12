#include "tester.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "button.h"
#include "config.h"
#include "pixel_strip.h"
#include "settings.h"
#include "status_led.h"

static const char *TAG = "tester";

// NVS-Schlüssel
#define KEY_MODE      "mode"
#define KEY_PIXELS    "pixels"
#define KEY_TESTMODE  "testmode"
#define KEY_ORDER     "order"
#define KEY_SPEED     "speed"     // Geschwindigkeit in 1/10 Hz
#define KEY_BRIGHT    "bright"    // Helligkeit in Prozent

#define MODES_COLOR  (PIXEL_MODE_BIT(PIXEL_MODE_RGB) | PIXEL_MODE_BIT(PIXEL_MODE_RGBW))
#define MODES_WHITE  PIXEL_MODE_BIT(PIXEL_MODE_W)
#define MODES_ALL    (MODES_COLOR | MODES_WHITE)

static const struct {
    const char *id;
    const char *label;
    uint32_t    modes;      // IC-Modi, in denen der Test angeboten wird
} s_test_modes[TEST_MODE_COUNT] = {
    [TEST_SEQUENCE] = { "sequence", "Ablauf (alle Tests nacheinander)",     MODES_ALL   },
    [TEST_COLORS]   = { "colors",   "Farbwechsel R/G/B/W",                  MODES_COLOR },
    [TEST_CHASE]    = { "chase",    "Lauflicht",                            MODES_ALL   },
    [TEST_WALK]     = { "walk",     "Farbmuster wandernd (R-G-B-W)",        MODES_COLOR },
    [TEST_RAINBOW]  = { "rainbow",  "Regenbogen",                           MODES_COLOR },
    [TEST_WHITE]    = { "white",    "Weiß-Lauflicht (Segment 1-2-3)",       MODES_WHITE },
};

static SemaphoreHandle_t s_lock;
static tester_config_t   s_cfg;          // aktiv (geschrieben nur im Tester-Task)
static tester_config_t   s_pending;      // angefordert
static atomic_bool       s_pending_flag;
static char              s_order[8];

// Laufende Funktion, gepackt in einen Wert: (tester_func_t << 16) | Wert.
// 0 = keine Funktion.
static _Atomic uint32_t  s_func;
static _Atomic uint32_t  s_func_since_s;    // letzte Änderung (Sekunden seit Start)

#define FUNC_PACK(f, v)  (((uint32_t)(f) << 16) | ((v) & 0xFFFFu))
#define FUNC_KIND(x)     ((tester_func_t)((x) >> 16))
#define FUNC_VALUE(x)    ((x) & 0xFFFFu)

// ---------------------------------------------------------------------------
// Testmodi
// ---------------------------------------------------------------------------

const char *test_mode_id(test_mode_t m)
{
    return m < TEST_MODE_COUNT ? s_test_modes[m].id : "";
}

const char *test_mode_label(test_mode_t m)
{
    return m < TEST_MODE_COUNT ? s_test_modes[m].label : "";
}

bool test_mode_from_id(const char *id, test_mode_t *m)
{
    if (!id) {
        return false;
    }
    for (int i = 0; i < TEST_MODE_COUNT; i++) {
        if (strcasecmp(id, s_test_modes[i].id) == 0) {
            *m = (test_mode_t)i;
            return true;
        }
    }
    return false;
}

uint32_t test_mode_pixel_modes(test_mode_t t)
{
    return t < TEST_MODE_COUNT ? s_test_modes[t].modes : 0;
}

bool test_mode_supports(test_mode_t t, pixel_mode_t mode)
{
    return mode < PIXEL_MODE_COUNT && (test_mode_pixel_modes(t) & PIXEL_MODE_BIT(mode));
}

// Testmodus beim Start bzw. wenn der gewählte im IC-Modus nicht läuft
static test_mode_t default_test_mode(pixel_mode_t mode)
{
    test_mode_t t;
    if (test_mode_from_id(DEFAULT_TEST_MODE, &t) && test_mode_supports(t, mode)) {
        return t;
    }
    return TEST_SEQUENCE;
}

// ---------------------------------------------------------------------------
// Hilfsfunktionen für Testmuster
// ---------------------------------------------------------------------------

// Helligkeit der laufenden Konfiguration (nur im Tester-Task benutzt)
static uint8_t s_brightness = TEST_BRIGHTNESS_DEFAULT;

static uint8_t scale(uint8_t v)
{
    return (uint8_t)((v * s_brightness) / 100);
}

// Testmuster brechen sofort ab, wenn eine neue Konfiguration, ein
// Tastendruck oder eine Funktion ansteht
static bool aborted(void)
{
    return atomic_load(&s_pending_flag) || button_long_press_pending()
           || atomic_load(&s_func) != 0;
}

static uint32_t uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

// Frame ausgeben. false = Test abbrechen.
static bool frame(pixel_strip_handle_t s)
{
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = pixel_strip_show(s);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ausgabe fehlgeschlagen: %s", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    static int64_t last_log;
    int64_t now = esp_timer_get_time();
    if (now - last_log > 5000000) { // höchstens alle 5 s loggen
        last_log = now;
        ESP_LOGI(TAG, "Frame: %lld us", now - t0);
    }
    return !aborted();
}

// Warten, aber bei Abbruch sofort zurück. false = Test abbrechen.
static bool wait_ms(int32_t ms)
{
    while (ms > 0) {
        if (aborted()) {
            return false;
        }
        int32_t step = ms > 20 ? 20 : ms;
        vTaskDelay(pdMS_TO_TICKS(step));
        ms -= step;
    }
    return !aborted();
}

// Weiß: bei RGBW über den W-Kanal, sonst über RGB
static void set_white(pixel_strip_handle_t s, size_t i, uint8_t v)
{
    if (pixel_strip_channels(s) == 4) {
        pixel_strip_set(s, i, 0, 0, 0, v);
    } else {
        pixel_strip_set(s, i, v, v, v, 0);
    }
}

// Farbrad 0..255 -> RGB
static void wheel(uint8_t pos, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (pos < 85) {
        *r = 255 - pos * 3; *g = pos * 3;       *b = 0;
    } else if (pos < 170) {
        pos -= 85;
        *r = 0;             *g = 255 - pos * 3; *b = pos * 3;
    } else {
        pos -= 170;
        *r = pos * 3;       *g = 0;             *b = 255 - pos * 3;
    }
}

// ---------------------------------------------------------------------------
// Testmuster
// ---------------------------------------------------------------------------

// Vollfarben: prüft alle Kanäle und die Farbreihenfolge, je Farbe hold_ms
static bool test_colors(pixel_strip_handle_t s, uint32_t hold_ms)
{
    static const struct { const char *name; uint8_t r, g, b, w; } colors[] = {
        { "Rot",            255, 0,   0,   0   },
        { "Grün",           0,   255, 0,   0   },
        { "Blau",           0,   0,   255, 0   },
        { "Weiß (RGB)",     255, 255, 255, 0   },
        { "Weiß (W-Kanal)", 0,   0,   0,   255 }, // nur bei RGBW
    };
    bool rgbw = pixel_strip_channels(s) == 4;
    for (size_t c = 0; c < sizeof(colors) / sizeof(colors[0]); c++) {
        if (colors[c].w && !rgbw) {
            continue;
        }
        ESP_LOGI(TAG, "Vollfarbe: %s", colors[c].name);
        int64_t t0 = esp_timer_get_time();
        pixel_strip_fill(s, scale(colors[c].r), scale(colors[c].g),
                         scale(colors[c].b), scale(colors[c].w));
        // Board-LED zeigt die Farbe mit, W-Kanal als Weiß
        if (colors[c].w) {
            status_led_set(255, 255, 255);
        } else {
            status_led_set(colors[c].r, colors[c].g, colors[c].b);
        }
        // Bildausgabe zählt zur Anzeigedauer, sonst wird es bei 6 Hz langsamer
        if (!frame(s)
            || !wait_ms((int32_t)hold_ms - (int32_t)((esp_timer_get_time() - t0) / 1000))) {
            status_led_off();
            return false;
        }
    }
    status_led_off();
    return true;
}

// Zählmuster: jedes 10. Pixel weiß, jedes 100. rot, jedes 1000. blau,
// letztes Pixel grün. Hilft beim Abzählen und Finden von Unterbrechungen.
// Im IC-Modus W entsprechen die Farben den Segmenten des ICs: 10. IC alle
// drei, 100. nur Segment 1, 1000. nur Segment 3, letzter nur Segment 2.
static bool test_count(pixel_strip_handle_t s)
{
    ESP_LOGI(TAG, "Zählmuster (10 = weiß, 100 = rot, 1000 = blau, letztes = grün)");
    const uint8_t on = scale(255);
    pixel_strip_clear(s);
    size_t n = pixel_strip_count(s);
    for (size_t i = 0; i < n; i++) {
        size_t nr = i + 1; // Pixel ab 1 zählen
        if (nr % 1000 == 0) {
            pixel_strip_set(s, i, 0, 0, on, 0);
        } else if (nr % 100 == 0) {
            pixel_strip_set(s, i, on, 0, 0, 0);
        } else if (nr % 10 == 0) {
            pixel_strip_set(s, i, on, on, on, 0);
        }
    }
    pixel_strip_set(s, n - 1, 0, on, 0, 0);
    return frame(s) && wait_ms(TEST_HOLD_MS * 3);
}

// Lauflicht: ein Block läuft einmal über alle Pixel, in etwa 100 Schritten
// zu je TEST_CHASE_STEP_MS, unabhängig von der Pixelanzahl (3000 Pixel:
// Block 30, 70 Pixel: Block 1). Dauer je Durchlauf also ca. 12 s.
static bool test_chase(pixel_strip_handle_t s)
{
    const uint8_t on = scale(255);
    const size_t n = pixel_strip_count(s);
    const size_t block = n >= 150 ? (n + 50) / 100 : 1;
    ESP_LOGI(TAG, "Lauflicht (Block %u)", (unsigned)block);
    for (size_t pos = 0; pos < n; pos += block) {
        int64_t t0 = esp_timer_get_time();
        pixel_strip_clear(s);
        for (size_t i = pos; i < pos + block && i < n; i++) {
            pixel_strip_set(s, i, on, on, on, 0);
        }
        if (!frame(s)
            || !wait_ms(TEST_CHASE_STEP_MS - (int32_t)((esp_timer_get_time() - t0) / 1000))) {
            return false;
        }
    }
    return true;
}

// Regenbogen, der langsam durchläuft. Die Farbverschiebung hängt an der
// Uhrzeit, nicht an der Bildanzahl: gleich schnell bei 70 wie bei 3000 Pixeln
// und ohne Sprung beim Wiederholen. Läuft duration_ms lang.
static bool test_rainbow(pixel_strip_handle_t s, uint32_t duration_ms)
{
    const size_t n = pixel_strip_count(s);
    const int64_t end = esp_timer_get_time() + (int64_t)duration_ms * 1000;
    ESP_LOGI(TAG, "Regenbogen");
    while (esp_timer_get_time() < end) {
        int64_t t0 = esp_timer_get_time();
        uint32_t phase = (uint32_t)(t0 / 1000 / TEST_RAINBOW_MS_PER_STEP);
        for (size_t i = 0; i < n; i++) {
            uint8_t r, g, b;
            wheel((uint8_t)(i * 256 / 300 + phase), &r, &g, &b);
            pixel_strip_set(s, i, scale(r), scale(g), scale(b), 0);
        }
        // höchstens 50 Bilder/s, sonst rechnet der Kern bei kurzen Strängen nur noch
        if (!frame(s) || !wait_ms(20 - (int32_t)((esp_timer_get_time() - t0) / 1000))) {
            return false;
        }
    }
    return true;
}

// Farbmuster wandernd: Blöcke aus TEST_WALK_BLOCK Pixeln, rot, grün, blau,
// weiß, rot … Das Muster rückt alle step_ms um ein Pixel weiter,
// jedes Pixel wechselt also nur alle TEST_WALK_BLOCK Schritte die Farbe.
// Läuft, bis abgebrochen wird.
static bool test_walk(pixel_strip_handle_t s, uint32_t step_ms)
{
    ESP_LOGI(TAG, "Farbmuster wandernd (R-G-B-W, Block %d, %d ms)",
             TEST_WALK_BLOCK, (int)step_ms);
    const uint8_t on = scale(255);
    const size_t n = pixel_strip_count(s);
    const uint32_t period = 4 * TEST_WALK_BLOCK;

    for (uint32_t step = 0;; step++) {
        int64_t t0 = esp_timer_get_time();
        const uint32_t shift = period - (step % period);
        for (size_t i = 0; i < n; i++) {
            switch (((i + shift) % period) / TEST_WALK_BLOCK) {
            case 0: pixel_strip_set(s, i, on, 0, 0, 0); break; // rot
            case 1: pixel_strip_set(s, i, 0, on, 0, 0); break; // grün
            case 2: pixel_strip_set(s, i, 0, 0, on, 0); break; // blau
            default: set_white(s, i, on);               break; // weiß
            }
        }
        // Board-LED zeigt die Farbe von Pixel 1
        static const uint8_t led[4][3] = { {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255} };
        const uint8_t *c = led[(shift % period) / TEST_WALK_BLOCK];
        status_led_set(c[0], c[1], c[2]);

        if (!frame(s)) {
            status_led_off();
            return false;
        }
        int32_t rest = (int32_t)step_ms - (int32_t)((esp_timer_get_time() - t0) / 1000);
        if (!wait_ms(rest)) {
            status_led_off();
            return false;
        }
    }
}

// Weiß-Lauflicht für weiße Streifen (IC-Modus W): an allen ICs leuchtet
// zuerst Segment 1 (Kanal R), dann 2 (G), dann 3 (B), jeweils
// step_ms lang. Wirkt wie ein einfaches Lauflicht.
// rounds = Anzahl Durchläufe, 0 = bis zum Abbruch.
static bool test_white(pixel_strip_handle_t s, uint32_t step_ms, uint32_t rounds)
{
    ESP_LOGI(TAG, "Weiß-Lauflicht (Segment 1-2-3, %d ms)", (int)step_ms);
    const uint8_t on = scale(255);
    for (uint32_t step = 0; rounds == 0 || step < rounds * 3; step++) {
        switch (step % 3) {
        case 0: pixel_strip_fill(s, on, 0, 0, 0); break;
        case 1: pixel_strip_fill(s, 0, on, 0, 0); break;
        default: pixel_strip_fill(s, 0, 0, on, 0); break;
        }
        if (!frame(s) || !wait_ms((int32_t)step_ms)) {
            return false;
        }
    }
    return true;
}

// Zeigt den aktiven IC-Typ an: alle Pixel blinken (Index + 1)-mal
static void signal_protocol(pixel_strip_handle_t s)
{
    const pixel_protocol_t *p = pixel_strip_protocol(s);
    int blinks = pixel_protocol_index(p) + 1;
    const uint8_t on = scale(255);

    ESP_LOGI(TAG, "Aktiver IC: %s %s (%s), %d x Blinken",
             p->name, pixel_mode_name(pixel_strip_mode(s)), pixel_strip_order(s), blinks);
    for (int i = 0; i < blinks; i++) {
        for (size_t k = 0; k < pixel_strip_count(s); k++) {
            set_white(s, k, on);
        }
        pixel_strip_show(s);
        vTaskDelay(pdMS_TO_TICKS(300));
        pixel_strip_clear(s);
        pixel_strip_show(s);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    vTaskDelay(pdMS_TO_TICKS(700));
}

// ---------------------------------------------------------------------------
// Konfiguration
// ---------------------------------------------------------------------------

bool tester_order_valid(const char *order, pixel_mode_t mode)
{
    const char *letters = pixel_mode_channels(mode) == 4 ? "RGBW" : "RGB";
    if (!order || strlen(order) != strlen(letters)) {
        return false;
    }
    for (const char *l = letters; *l; l++) {
        const char *p = strchr(order, *l);
        if (!p || strchr(p + 1, *l)) {   // fehlt oder doppelt
            return false;
        }
    }
    return true;
}

bool tester_speed_valid(uint32_t speed_x10)
{
    return speed_x10 >= TEST_SPEED_MIN_X10 && speed_x10 <= TEST_SPEED_MAX_X10
           && speed_x10 % TEST_SPEED_STEP_X10 == 0;
}

bool tester_brightness_valid(uint32_t percent)
{
    return percent >= TEST_BRIGHTNESS_MIN && percent <= TEST_BRIGHTNESS_MAX
           && percent % TEST_BRIGHTNESS_STEP == 0;
}

// Eigene Farbreihenfolge oder NULL (= Standard des ICs)
static const char *cfg_order(const tester_config_t *c)
{
    return c->order[0] ? c->order : NULL;
}

// Dauer eines Animationsschritts in ms
static uint32_t cfg_step_ms(const tester_config_t *c)
{
    return 10000 / c->speed_x10;
}

static bool config_valid(const tester_config_t *c)
{
    return c->protocol && pixel_protocol_index(c->protocol) >= 0
           && pixel_protocol_supports(c->protocol, c->mode)
           && c->pixel_count >= 1 && c->pixel_count <= PIXEL_MAX_COUNT
           && c->test_mode < TEST_MODE_COUNT
           && test_mode_supports(c->test_mode, c->mode)
           && tester_speed_valid(c->speed_x10)
           && tester_brightness_valid(c->brightness)
           && (c->order[0] == 0 || tester_order_valid(c->order, c->mode));
}

static esp_err_t save_config(const tester_config_t *c)
{
    esp_err_t err = settings_set_protocol(c->protocol->name);
    if (err == ESP_OK) err = settings_set_str(KEY_MODE, pixel_mode_name(c->mode));
    if (err == ESP_OK) err = settings_set_u32(KEY_PIXELS, c->pixel_count);
    if (err == ESP_OK) err = settings_set_str(KEY_TESTMODE, test_mode_id(c->test_mode));
    if (err == ESP_OK) err = settings_set_str(KEY_ORDER, c->order);
    if (err == ESP_OK) err = settings_set_u32(KEY_SPEED, c->speed_x10);
    if (err == ESP_OK) err = settings_set_u32(KEY_BRIGHT, c->brightness);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Konfiguration nicht gespeichert: %s", esp_err_to_name(err));
    }
    return err;
}

static void load_config(tester_config_t *c)
{
    char buf[32];

    c->protocol = NULL;
    if (settings_get_protocol(buf, sizeof(buf)) == ESP_OK) {
        c->protocol = pixel_protocol_find(buf);
    }
    if (!c->protocol) {
        c->protocol = pixel_protocol_find(DEFAULT_PROTOCOL);
    }
    if (!c->protocol) {
        c->protocol = &pixel_protocols[0];
    }

    c->mode = pixel_protocol_default_mode(c->protocol);
    pixel_mode_t m;
    if (settings_get_str(KEY_MODE, buf, sizeof(buf)) == ESP_OK
        && pixel_mode_from_name(buf, &m) && pixel_protocol_supports(c->protocol, m)) {
        c->mode = m;
    }

    uint32_t n;
    c->pixel_count = PIXEL_DEFAULT_COUNT;
    if (settings_get_u32(KEY_PIXELS, &n) == ESP_OK && n >= 1 && n <= PIXEL_MAX_COUNT) {
        c->pixel_count = (uint16_t)n;
    }

    test_mode_t t;
    c->test_mode = default_test_mode(c->mode);
    if (settings_get_str(KEY_TESTMODE, buf, sizeof(buf)) == ESP_OK && test_mode_from_id(buf, &t)
        && test_mode_supports(t, c->mode)) {
        c->test_mode = t;
    }

    c->speed_x10 = TEST_SPEED_DEFAULT_X10;
    if (settings_get_u32(KEY_SPEED, &n) == ESP_OK && tester_speed_valid(n)) {
        c->speed_x10 = (uint8_t)n;
    }

    c->brightness = TEST_BRIGHTNESS_DEFAULT;
    if (settings_get_u32(KEY_BRIGHT, &n) == ESP_OK && tester_brightness_valid(n)) {
        c->brightness = (uint8_t)n;
    }

    // Eigene Farbreihenfolge nur, wenn sie zum IC-Modus passt
    c->order[0] = 0;
    if (settings_get_str(KEY_ORDER, buf, sizeof(buf)) == ESP_OK && tester_order_valid(buf, c->mode)) {
        snprintf(c->order, sizeof(c->order), "%s", buf);
    }
}

static void publish(pixel_strip_handle_t s, const tester_config_t *c)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *c;
    s_brightness = c->brightness;
    snprintf(s_order, sizeof(s_order), "%s", pixel_strip_order(s));
    xSemaphoreGive(s_lock);
}

// Übernimmt eine Konfiguration im Tester-Task
static void apply_config(pixel_strip_handle_t s, const tester_config_t *c)
{
    tester_config_t old;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    old = s_cfg;
    xSemaphoreGive(s_lock);

    bool strip_changed = c->protocol != old.protocol || c->mode != old.mode
                         || strcmp(c->order, old.order) != 0
                         || c->pixel_count != old.pixel_count;
    if (strip_changed) {
        // Alten Strang dunkel schalten, bevor sich Protokoll/Anzahl ändern
        pixel_strip_clear(s);
        pixel_strip_show(s);
        esp_err_t err = pixel_strip_configure(s, c->protocol, c->mode, cfg_order(c), c->pixel_count);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Konfiguration fehlgeschlagen (%s), behalte alte", esp_err_to_name(err));
            pixel_strip_configure(s, old.protocol, old.mode, cfg_order(&old), old.pixel_count);
            return;
        }
    }
    publish(s, c);
    ESP_LOGI(TAG, "Konfiguration: %s %s (%s%s), %u Pixel, Test: %s, %u,%u Hz, %u %%",
             c->protocol->name, pixel_mode_name(c->mode), pixel_strip_order(s),
             c->order[0] ? ", eigene Reihenfolge" : "", c->pixel_count,
             test_mode_label(c->test_mode), (unsigned)(c->speed_x10 / 10),
             (unsigned)(c->speed_x10 % 10), (unsigned)c->brightness);
    if (c->protocol != old.protocol) {
        signal_protocol(s);
    }
}

// BOOT-Taste: nächster IC-Typ der Tabelle (mit dessen Standardmodus)
static void next_protocol(pixel_strip_handle_t s)
{
    tester_config_t c;
    tester_get_config(&c);
    int idx = pixel_protocol_index(c.protocol);
    c.protocol = &pixel_protocols[(idx + 1) % pixel_protocol_count];
    c.mode = pixel_protocol_default_mode(c.protocol);
    if (!test_mode_supports(c.test_mode, c.mode)) {
        c.test_mode = default_test_mode(c.mode);
    }
    c.order[0] = 0;               // anderer IC: dessen Standard-Reihenfolge
    atomic_store(&s_func, 0);     // laufende Funktion beenden
    ESP_LOGI(TAG, "BOOT-Taste: Wechsel auf %s", c.protocol->name);
    save_config(&c);
    apply_config(s, &c);
}

static void run_test(pixel_strip_handle_t s, const tester_config_t *c)
{
    const bool white = pixel_strip_mode(s) == PIXEL_MODE_W;

    const uint32_t step = cfg_step_ms(c);

    switch (c->test_mode) {
    case TEST_COLORS:
        test_colors(s, step);
        break;
    case TEST_CHASE:
        test_chase(s);
        break;
    case TEST_WALK:
        test_walk(s, step);
        break;
    case TEST_RAINBOW:
        test_rainbow(s, TEST_RAINBOW_MS);
        break;
    case TEST_WHITE:
        test_white(s, step, 0);
        break;
    case TEST_SEQUENCE:
    default:
        if (white) {
            // Weiße Streifen: Farbtests sind hier sinnlos
            (void)(test_white(s, step, 3) && test_count(s) && test_chase(s));
        } else {
            (void)(test_colors(s, TEST_HOLD_MS) && test_count(s) && test_chase(s) && test_rainbow(s, TEST_RAINBOW_MS));
        }
        break;
    }
}

// Pixel-Anzahl ermitteln: nur Pixel n (ab 1) leuchtet weiß
// (bei W alle drei Segmente des ICs)
static void draw_locate(pixel_strip_handle_t s, uint32_t n)
{
    pixel_strip_clear(s);
    set_white(s, n - 1, scale(255));
}

// Farbreihenfolge ermitteln: an den ersten ORDER_PIXELS Pixeln leuchtet nur
// der Kanal an Position ch (ab 1) auf der Leitung. Die Farbe dazu liefert
// die eingestellte Reihenfolge: steht dort an Position ch z. B. "G", landet
// der Grünwert genau in diesem Byte.
static void draw_order(pixel_strip_handle_t s, uint32_t ch)
{
    const char *order = pixel_strip_order(s);
    const uint8_t on = scale(255);
    uint8_t r = 0, g = 0, b = 0, w = 0;
    switch (order[ch - 1]) {
    case 'R': r = on; break;
    case 'G': g = on; break;
    case 'B': b = on; break;
    case 'W': w = on; break;
    }
    pixel_strip_clear(s);
    size_t n = pixel_strip_count(s) < ORDER_PIXELS ? pixel_strip_count(s) : ORDER_PIXELS;
    for (size_t i = 0; i < n; i++) {
        pixel_strip_set(s, i, r, g, b, w);
    }
}

static const char *func_name(tester_func_t f)
{
    return f == TESTER_FUNC_LOCATE ? "Pixel-Anzahl ermitteln" : "Farbreihenfolge ermitteln";
}

// Läuft eine Funktion, bis sie beendet oder gewechselt wird, eine neue
// Konfiguration oder ein Tastendruck ansteht oder FUNC_TIMEOUT_S ohne
// Änderung vergangen sind. Danach gilt wieder die eingestellte Pixel-Anzahl.
static void run_function(pixel_strip_handle_t s, const tester_config_t *c)
{
    const uint32_t start = atomic_load(&s_func);
    const tester_func_t kind = FUNC_KIND(start);
    if (kind != TESTER_FUNC_LOCATE && kind != TESTER_FUNC_ORDER) {
        atomic_store(&s_func, 0);
        return;
    }

    // Pixel-Anzahl ermitteln gibt den ganzen Bereich aus, damit auch Pixel
    // hinter der eingestellten Anzahl leuchten und ein zuvor leuchtendes
    // sicher wieder ausgeht
    const size_t count = kind == TESTER_FUNC_LOCATE ? PIXEL_MAX_COUNT : c->pixel_count;
    pixel_strip_clear(s);
    pixel_strip_show(s);
    if (pixel_strip_count(s) != count
        && pixel_strip_configure(s, c->protocol, c->mode, cfg_order(c), count) != ESP_OK) {
        ESP_LOGE(TAG, "%s: Strang nicht umstellbar", func_name(kind));
        atomic_store(&s_func, 0);
        return;
    }
    ESP_LOGI(TAG, "%s gestartet", func_name(kind));

    uint32_t shown = 0;
    while (!atomic_load(&s_pending_flag) && !button_long_press_pending()) {
        uint32_t f = atomic_load(&s_func);
        if (FUNC_KIND(f) != kind) {
            break;   // beendet oder andere Funktion
        }
        if (uptime_s() - atomic_load(&s_func_since_s) > FUNC_TIMEOUT_S) {
            ESP_LOGI(TAG, "%s: Zeit abgelaufen", func_name(kind));
            atomic_compare_exchange_strong(&s_func, &f, 0);
            break;
        }
        if (f != shown) {
            if (kind == TESTER_FUNC_LOCATE) {
                draw_locate(s, FUNC_VALUE(f));
            } else {
                draw_order(s, FUNC_VALUE(f));
            }
            pixel_strip_show(s);
            shown = f;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    ESP_LOGI(TAG, "%s beendet", func_name(kind));
    pixel_strip_clear(s);
    pixel_strip_show(s);
    if (pixel_strip_count(s) != c->pixel_count
        && pixel_strip_configure(s, c->protocol, c->mode, cfg_order(c), c->pixel_count) != ESP_OK) {
        ESP_LOGE(TAG, "Pixel-Anzahl nicht wiederherstellbar");
    }
}

static void tester_task(void *arg)
{
    tester_config_t c;
    tester_get_config(&c);

    // RMT-Kanal (und sein Interrupt) wird hier auf Kern 1 angelegt
    const pixel_strip_config_t sc = {
        .gpio          = PIXEL_GPIO,
        .resolution_hz = PIXEL_RMT_RESOLUTION_HZ,
        .protocol      = c.protocol,
        .mode          = c.mode,
        .order         = cfg_order(&c),
        .pixel_count   = c.pixel_count,
    };
    pixel_strip_handle_t strip;
    ESP_ERROR_CHECK(pixel_strip_new(&sc, &strip));
    status_led_init();   // nach dem Strang: der bekommt den DMA-Kanal
    publish(strip, &c);
    signal_protocol(strip);

    while (1) {
        if (atomic_exchange(&s_pending_flag, false)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            c = s_pending;
            xSemaphoreGive(s_lock);
            apply_config(strip, &c);
            continue;
        }
        if (button_take_long_press()) {
            next_protocol(strip);
            continue;
        }
        tester_get_config(&c);
        if (atomic_load(&s_func) != 0) {
            run_function(strip, &c);
            continue;
        }
        run_test(strip, &c);
    }
}

// ---------------------------------------------------------------------------
// Öffentliche API
// ---------------------------------------------------------------------------

esp_err_t tester_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "kein Speicher");
    load_config(&s_cfg);
    snprintf(s_order, sizeof(s_order), "%s", cfg_order(&s_cfg) ? s_cfg.order : s_cfg.protocol->order[s_cfg.mode]);

    BaseType_t ok = xTaskCreatePinnedToCore(tester_task, "tester", 6144, NULL, 5, NULL, 1);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "Task");
    return ESP_OK;
}

void tester_get_config(tester_config_t *cfg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *cfg = atomic_load(&s_pending_flag) ? s_pending : s_cfg;
    xSemaphoreGive(s_lock);
}

const char *tester_order(void)
{
    return s_order;
}

esp_err_t tester_set_config(const tester_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg && config_valid(cfg), ESP_ERR_INVALID_ARG, TAG, "ungültige Konfiguration");
    save_config(cfg);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pending = *cfg;
    atomic_store(&s_func, 0);
    atomic_store(&s_pending_flag, true);
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

// Startet/ändert eine Funktion; value 0 beendet sie (nur wenn sie läuft)
static void func_set(tester_func_t kind, uint32_t value)
{
    atomic_store(&s_func_since_s, uptime_s());
    if (value == 0) {
        uint32_t cur = atomic_load(&s_func);
        if (FUNC_KIND(cur) == kind) {
            atomic_compare_exchange_strong(&s_func, &cur, 0);
        }
        return;
    }
    atomic_store(&s_func, FUNC_PACK(kind, value));
}

esp_err_t tester_locate(uint32_t pixel)
{
    ESP_RETURN_ON_FALSE(pixel <= PIXEL_MAX_COUNT, ESP_ERR_INVALID_ARG, TAG, "Pixel %lu", (unsigned long)pixel);
    func_set(TESTER_FUNC_LOCATE, pixel);
    return ESP_OK;
}

esp_err_t tester_order_channel(uint32_t channel)
{
    if (channel != 0) {
        tester_config_t c;
        tester_get_config(&c);
        ESP_RETURN_ON_FALSE(c.mode != PIXEL_MODE_W, ESP_ERR_INVALID_STATE, TAG, "nicht im IC-Modus W");
        ESP_RETURN_ON_FALSE(channel <= pixel_mode_channels(c.mode), ESP_ERR_INVALID_ARG, TAG,
                            "Kanal %lu", (unsigned long)channel);
    }
    func_set(TESTER_FUNC_ORDER, channel);
    return ESP_OK;
}

void tester_func_stop(void)
{
    atomic_store(&s_func, 0);
}

void tester_func_get(tester_func_state_t *st)
{
    uint32_t f = atomic_load(&s_func);
    st->func  = FUNC_KIND(f);
    st->value = FUNC_VALUE(f);
}
