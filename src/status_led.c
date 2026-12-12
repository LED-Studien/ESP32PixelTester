#include "status_led.h"

#include "esp_log.h"

#include "config.h"
#include "pixel_backend.h"

static const char *TAG = "status_led";

// WS2812B, Werte innerhalb der Toleranzen alter und neuer Datenblätter
// (T0H 220–380/400±150, T1H 580–1000/800±150 ns …), Reset > 280 µs
static const pixel_onewire_timing_t WS2812_TIMING = {
    .t0h_ns = 350, .t0l_ns = 900,
    .t1h_ns = 750, .t1l_ns = 600, .reset_us = 300,
};

static pixel_backend_t *s_led;
static uint32_t         s_last = UINT32_MAX;   // zuletzt gesendete Farbe (0x00RRGGBB)

esp_err_t status_led_init(void)
{
    if (STATUS_LED_GPIO < 0) {
        return ESP_OK;
    }
    esp_err_t err = pixel_backend_onewire_rmt_new(STATUS_LED_GPIO, &WS2812_TIMING,
                                                  PIXEL_RMT_RESOLUTION_HZ, false, &s_led);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Board-LED an GPIO %d nicht verfügbar: %s", STATUS_LED_GPIO,
                 esp_err_to_name(err));
        s_led = NULL;
        return err;
    }
    ESP_LOGI(TAG, "Board-LED an GPIO %d", STATUS_LED_GPIO);
    status_led_off();
    return ESP_OK;
}

void status_led_set(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_led) {
        return;
    }
    const uint8_t grb[3] = {
        (uint8_t)(g * STATUS_LED_BRIGHTNESS / 255),
        (uint8_t)(r * STATUS_LED_BRIGHTNESS / 255),
        (uint8_t)(b * STATUS_LED_BRIGHTNESS / 255),
    };
    uint32_t c = ((uint32_t)grb[1] << 16) | ((uint32_t)grb[0] << 8) | grb[2];
    if (c == s_last) {
        return;
    }
    if (s_led->show(s_led, grb, sizeof(grb)) == ESP_OK) {
        s_last = c;
    }
}

void status_led_off(void)
{
    status_led_set(0, 0, 0);
}
