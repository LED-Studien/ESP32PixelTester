// ESP32 Pixel Tester – 1 Ausgang, bis 3000 Pixel, mehrere IC-Typen
// ESP32-S3, RMT mit DMA, WLAN mit Weboberfläche und JSON-API.
//
// Konfiguration: config.h (Hardware, Grenzen), pixel_protocol.c (IC-Typen),
// Einstellungen zur Laufzeit über Webseite/API (tester.c, im NVS gespeichert).
//
// BOOT-Taste 3 s halten und loslassen: nächster IC-Typ.
// BOOT-Taste 10 s halten: WLAN-Zugangsdaten löschen, Access Point einschalten.
//
// Die Pixelausgabe läuft auf Kern 1, WLAN/Webserver auf Kern 0.

#include "esp_log.h"

#include "button.h"
#include "config.h"
#include "dns_server.h"
#include "settings.h"
#include "tester.h"
#include "web_server.h"
#include "wifi_mgr.h"

static const char *TAG = "main";

static void on_button_very_long(void)
{
    ESP_LOGW(TAG, "BOOT-Taste 10 s: WLAN wird zurückgesetzt");
    wifi_mgr_forget();
}

void app_main(void)
{
    ESP_LOGI(TAG, "Pixel Tester %s", FW_VERSION);
    ESP_ERROR_CHECK(settings_init());
    ESP_ERROR_CHECK(button_init(BUTTON_GPIO, BUTTON_LONG_PRESS_MS,
                                BUTTON_VERY_LONG_MS, on_button_very_long));

    // Pixelausgabe zuerst, damit sie unabhängig vom WLAN sofort läuft
    ESP_ERROR_CHECK(tester_start());

    ESP_ERROR_CHECK(wifi_mgr_start());
    ESP_ERROR_CHECK(dns_server_start());
    ESP_ERROR_CHECK(web_server_start());
}
