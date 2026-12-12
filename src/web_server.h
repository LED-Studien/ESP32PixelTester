#pragma once

// Webserver: liefert die Webseite aus dem LittleFS (data/ -> /www) und die
// JSON-API unter /api/... Leitet bei aktivem AP fremde Hosts auf die
// Startseite um (Captive Portal).
//
// API (Webseite und spätere Android-App nutzen dieselbe Schnittstelle):
//   GET  /api/info           Gerät, Version, Protokoll
//   GET  /api/wifi/status    AP/Client-Status, IP, Test neuer Zugangsdaten
//   GET  /api/wifi/scan      gefundene Netze
//   POST /api/wifi/connect   {"ssid": "...", "password": "..."}
//   POST /api/wifi/ap_off    Access Point sofort abschalten
//   POST /api/wifi/forget    Zugangsdaten löschen, nur AP
//   GET  /api/config         IC-Typ, Modus, Pixelanzahl, Testmodus + Auswahlmöglichkeiten
//   POST /api/config         {"ic", "mode", "order", "pixel_count", "test_mode"} (alle optional,
//                            Testmodus muss zum IC-Modus passen)
//   GET  /api/functions      Zustand der Funktionen (aktive, Pixel, Kanal …)
//   POST /api/functions/locate  {"pixel": n}: nur Pixel n leuchtet, 0 = beenden
//   POST /api/functions/order   {"channel": k}: Kanal k an den ersten Pixeln, 0 = beenden
//   POST /api/functions/stop    laufende Funktion beenden
//   GET  /api/captive        Captive-Portal-API (RFC 8908)

#include "esp_err.h"

esp_err_t web_server_start(void);
