#pragma once

// WLAN-Verwaltung: Access Point, Client, automatisches Ausweichen auf den AP,
// mDNS (Hostname + Dienst _pixeltester._tcp).
//
// Ablauf:
//  - Keine Zugangsdaten gespeichert: nur Access Point.
//  - Zugangsdaten gespeichert: Client-Verbindung versuchen; klappt das nicht
//    innerhalb WIFI_BOOT_TIMEOUT_S, Access Point einschalten.
//  - Verbindung verloren: nach WIFI_LOST_TIMEOUT_S Access Point einschalten,
//    im Hintergrund alle WIFI_RETRY_INTERVAL_S erneut verbinden.
//  - Neue Zugangsdaten (wifi_mgr_connect): AP bleibt während des Tests aktiv,
//    nach Erfolg werden sie gespeichert und der AP geht nach
//    WIFI_AP_OFF_DELAY_S aus (oder sofort per wifi_mgr_ap_off).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_TEST_IDLE,
    WIFI_TEST_CONNECTING,
    WIFI_TEST_OK,
    WIFI_TEST_FAILED,
} wifi_test_state_t;

typedef struct {
    // Access Point
    bool  ap_active;
    char  ap_ssid[33];
    char  ap_ip[16];
    int   ap_clients;
    int   ap_off_in_s;          // -1 = keine Abschaltung geplant

    // Client
    bool  sta_configured;       // Zugangsdaten gespeichert
    char  sta_ssid[33];
    bool  sta_connected;        // IP-Adresse erhalten
    char  sta_ip[16];
    int   sta_rssi;

    // Test neuer Zugangsdaten
    wifi_test_state_t test_state;
    char  test_ssid[33];
    char  test_error[64];

    char  hostname[32];         // ohne ".local"
} wifi_status_t;

typedef struct {
    char   ssid[33];
    int8_t rssi;
    bool   secure;
} wifi_scan_entry_t;

esp_err_t   wifi_mgr_start(void);

void        wifi_mgr_get_status(wifi_status_t *st);
const char *wifi_mgr_hostname(void);      // z. B. "pixeltester-e234"
const char *wifi_mgr_device_name(void);   // z. B. "PixelTester-E234"
bool        wifi_mgr_ap_active(void);

// Sucht Netze (blockiert ca. 2–4 s). max = Größe von out.
esp_err_t   wifi_mgr_scan(wifi_scan_entry_t *out, size_t max, size_t *count);

// Neue Zugangsdaten testen (asynchron, Ergebnis über wifi_mgr_get_status)
esp_err_t   wifi_mgr_connect(const char *ssid, const char *password);

// Access Point sofort abschalten (nur wenn als Client verbunden)
esp_err_t   wifi_mgr_ap_off(void);

// Zugangsdaten löschen, nur noch Access Point
esp_err_t   wifi_mgr_forget(void);

#ifdef __cplusplus
}
#endif
