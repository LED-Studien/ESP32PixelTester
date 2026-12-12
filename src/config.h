#pragma once

#define FW_VERSION              "0.4.3"

// ---------------------------------------------------------------------------
// Hardware
// ---------------------------------------------------------------------------

// Datenausgang zu den Pixeln (über Pegelwandler 3,3 V -> 5 V!)
// Nicht verwenden: Strapping-Pins 0, 3, 45, 46 und USB-Pins 19, 20.
#define PIXEL_GPIO              18

// Anzahl der Pixel am Ausgang: Obergrenze und Wert beim allerersten Start
// (danach gilt die im NVS gespeicherte Einstellung der Webseite)
#define PIXEL_MAX_COUNT         3500
#define PIXEL_DEFAULT_COUNT     3000

// RMT-Auflösung: 40 MHz = 25 ns pro Tick (aus 80 MHz, Teiler 2)
#define PIXEL_RMT_RESOLUTION_HZ 40000000

// BOOT-Taste (ESP32-S3-DevKitC-1: GPIO 0, aktiv Low)
#define BUTTON_GPIO             0
// 3 s halten und loslassen: Protokoll wechseln
#define BUTTON_LONG_PRESS_MS    3000
// 10 s halten: WLAN-Zugangsdaten löschen, Access Point einschalten
#define BUTTON_VERY_LONG_MS     10000

// RGB-LED auf dem Board (WS2812/SK6812). ESP32-S3-DevKitC-1 v1.0 und
// Nachbauten wie YD-ESP32-S3 (USB-Seriell CH343): GPIO 48, bei manchen
// Nachbauten erst nach Schließen der Lötbrücke "RGB". DevKitC-1 v1.1: GPIO 38.
// -1 = keine Board-LED.
#define STATUS_LED_GPIO         48
#define STATUS_LED_BRIGHTNESS   32      // 0..255, die LED ist sehr hell

// ---------------------------------------------------------------------------
// WLAN
// ---------------------------------------------------------------------------

// Access Point: SSID = Präfix + letzte 2 Byte der MAC, offen (kein Passwort)
#define WIFI_AP_SSID_PREFIX     "PixelTester-"
// AP-Adresse. Bewusst KEINE private Adresse (192.168.x.x): Android wertet eine
// private DNS-Antwort für seine Prüfadresse als "kein Internet" und zeigt dann
// keine Anmeldeseite (Captive Portal) an.
#define WIFI_AP_IP_STR          "4.3.2.1"
#define WIFI_AP_NETMASK_STR     "255.255.255.0"
#define WIFI_AP_CHANNEL         1
#define WIFI_AP_MAX_CLIENTS     4

// mDNS-/DHCP-Hostname = Präfix + letzte 2 Byte der MAC (-> pixeltester-xxxx.local)
#define WIFI_HOSTNAME_PREFIX    "pixeltester-"

// Zeiten in Sekunden
#define WIFI_BOOT_TIMEOUT_S     20   // nach Start: so lange Client-Verbindung versuchen, dann AP
#define WIFI_LOST_TIMEOUT_S     30   // Verbindung verloren: so lange warten, dann AP
#define WIFI_RETRY_INTERVAL_S   180  // bei aktivem AP: so oft erneut verbinden (nur ohne AP-Clients)
#define WIFI_TEST_TIMEOUT_S     20   // neue Zugangsdaten: max. Zeit bis zur IP-Adresse
#define WIFI_AP_OFF_DELAY_S     120  // nach erfolgreicher Umstellung: AP spätestens dann aus

// ---------------------------------------------------------------------------
// Webserver
// ---------------------------------------------------------------------------

// 1 = DNS-Anfragen und Captive-Portal-Umleitungen im Log ausgeben (Fehlersuche)
#define CAPTIVE_DEBUG           0

#define WEB_FS_BASE             "/www"     // Mountpunkt der Webseite
#define WEB_FS_LABEL            "storage"  // Partition (partitions.csv)

// ---------------------------------------------------------------------------
// Protokoll
// ---------------------------------------------------------------------------

// Protokoll beim allerersten Start (danach gilt das im NVS gespeicherte).
// Namen und Timing siehe pixel_protocol.c
#define DEFAULT_PROTOCOL        "WS2811"

// Testmodus beim allerersten Start (IDs siehe tester.c)
#define DEFAULT_TEST_MODE       "sequence"

// Farbmuster wandernd: Pixel je Farbblock
#define TEST_WALK_BLOCK         5

// Geschwindigkeit der Testmodi "Farbwechsel", "Farbmuster wandernd" und
// "Weiß-Lauflicht" in Schritten pro Sekunde (Hz), einstellbar über Webseite/API in
// 0,5-Hz-Schritten. Intern in 1/10 Hz.
#define TEST_SPEED_MIN_X10      5       // 0,5 Hz = 2 s je Schritt
#define TEST_SPEED_MAX_X10      60      // 6 Hz = 167 ms je Schritt (Bild bei 3000 Pixeln ca. 121 ms)
#define TEST_SPEED_STEP_X10     5       // 0,5 Hz
#define TEST_SPEED_DEFAULT_X10  20      // 2 Hz = 500 ms (bisheriger fester Wert)

// Funktionen (Pixel-Anzahl, Farbreihenfolge ermitteln): enden nach so vielen
// Sekunden ohne Änderung, falls die Webseite/App einfach geschlossen wird
#define FUNC_TIMEOUT_S          600

// Farbreihenfolge ermitteln: so viele Pixel am Anfang leuchten
#define ORDER_PIXELS            10

// ---------------------------------------------------------------------------
// Testprogramm
// ---------------------------------------------------------------------------

// Helligkeit der Testmuster und Funktionen in Prozent, einstellbar über
// Webseite/API. Bei vielen Pixeln auf das Netzteil achten!
#define TEST_BRIGHTNESS_MIN     10
#define TEST_BRIGHTNESS_MAX     100
#define TEST_BRIGHTNESS_STEP    5
#define TEST_BRIGHTNESS_DEFAULT 25      // = bisheriger fester Wert 64/255

// Lauflicht: Dauer eines Schritts in ms (ca. 100 Schritte je Durchlauf)
#define TEST_CHASE_STEP_MS      120

// Regenbogen: alle so viele ms verschiebt sich die Farbe um 1 von 256
// (30 ms = ein voller Farbumlauf in ca. 7,7 s) und Dauer im Ablauf
#define TEST_RAINBOW_MS_PER_STEP 30
#define TEST_RAINBOW_MS         12000

// Anzeigedauer der Vollfarben im Ablauf (sequence) in ms
#define TEST_HOLD_MS            1500
