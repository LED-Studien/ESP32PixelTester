# ESP32 Pixel Tester

Testgerät für adressierbare Pixel (WS2811, WS2814, weitere Protokolle geplant): **ein Ausgang, bis zu 3500 Pixel**.
Die Bildrate ist nebensächlich, wichtig sind ein zuverlässiges, datenblattgenaues Timing und ein stabiler Betrieb (auch mit aktivem WLAN).

## Entscheidung

**ESP32-S3 mit RMT-Peripherie und DMA** (ESP-IDF, eigener Treiber auf Basis der RMT-API mit `with_dma = true`).

---

## Projekt (PlatformIO)

| | |
|---|---|
| Plattform | [pioarduino](https://github.com/pioarduino/platform-espressif32) 55.03.313 |
| Framework | ESP-IDF 5.5.6 (`framework = espidf`, ohne Arduino) |
| Board | `esp32-s3-devkitc-1`, eingestellt auf 16 MB Flash (N16R8, PSRAM derzeit nicht genutzt) |
| DATA-Pin | `GPIO 18`, für RMT-DMA-Ausgabe |


### Struktur

```
platformio.ini             PlatformIO-Konfiguration (16 MB, Partitionen, LittleFS)
partitions.csv             Partitionstabelle: NVS, 2 × App (OTA), Dateisystem
CMakeLists.txt             ESP-IDF-Projekt
sdkconfig.defaults         Flash 16 MB, CPU 240 MHz, FreeRTOS 1000 Hz, HTTP-Header 1024
data/                      Webseite (index.html, app.js, style.css) -> LittleFS
src/idf_component.yml      externe Komponenten: espressif/mdns, joltwallet/littlefs
src/config.h               GPIO, Pixelanzahl, Taster, WLAN-Zeiten, Standardprotokoll
src/pixel_protocol.c/.h    Tabelle der Protokolle (Name, Kanäle, Farbreihenfolge, Timing)
src/pixel_strip.c/.h       Pixelpuffer, Farbreihenfolge, Protokollwechsel zur Laufzeit
src/pixel_backend.h        Schnittstelle für Ausgabe-Backends
src/pixel_backend_rmt.c    Backend Eindraht-Protokolle: RMT mit DMA, Encoder (Bytes + Reset)
src/button.c/.h            BOOT-Taste: 3 s (Protokoll), 10 s (WLAN-Reset)
src/settings.c/.h          Einstellungen im NVS (Konfiguration, WLAN-Zugangsdaten)
src/tester.c/.h            Konfiguration (IC, Modus, Pixel, Testmodus), Testmuster (Kern 1)
src/status_led.c/.h        RGB-LED auf dem Board (WS2812, GPIO 48), eigener RMT-Kanal ohne DMA
src/wifi_mgr.c/.h          WLAN: Access Point, Client, Ausweichen auf AP, mDNS
src/dns_server.c/.h        DNS für das Captive Portal
src/web_server.c/.h        Webserver: Dateien aus LittleFS + JSON-API, Captive-Portal-Umleitung
src/main.c                 Start: NVS, Taster, Tester, WLAN, DNS, Webserver
```

Aufbau in Schichten:

```
tester.c (Testmuster, Konfiguration)
   │  pixel_strip_set(r, g, b, w) / pixel_strip_show()
pixel_strip.c ── ordnet Farben nach Reihenfolge ("RGB", "GRB", "RGBW" …) in den Puffer
   │  backend->show(bytes)
pixel_backend_rmt.c ── Eindraht, selbsttaktend (WS2811, WS2814 …)
   (später z. B. pixel_backend_spi.c für Takt + Daten wie APA102/SK9822/WS2801)
```

### Protokolle

| Name (IC-Typ) | IC-Modus | Reihenfolge | T0H / T0L | T1H / T1L | Reset | Frame bei 3000 Pixeln |
|---|---|---|---|---|---|---|
| WS2811 | RGB, W | RGB | 250 / 1000 ns | 600 / 650 ns | 300 µs | ca. 90 ms (~11 fps) |
| WS2814 | RGBW | RGBW | 300 / 950 ns | 750 / 600 ns | 350 µs | ca. 125 ms (~8 fps) |

**IC-Modus:** Jeder IC-Typ trägt in `order[]` je unterstütztem Modus eine Farbreihenfolge. Modi: **RGB** (3 Kanäle), **RGBW** (4 Kanäle) und **W** (3 Kanäle, weiße Pixel-Streifen: ein IC steuert 3 weiße Pixel bzw. Segmente hintereinander; die Pixel-Anzahl zählt dann die ICs). Hat ein IC nur einen Modus (WS2814 nur RGBW), ist der Modus durch den IC festgelegt und auf der Webseite nicht wählbar. ICs, die beide Modi können (z. B. später SK6812), bekommen einfach zwei Einträge.

**Neues Protokoll hinzufügen:** Eintrag in `pixel_protocols[]` in [src/pixel_protocol.c](src/pixel_protocol.c) ergänzen. Es erscheint dann automatisch in der Auswahl der Webseite und beim Durchschalten per BOOT-Taste. Für Eindraht-Protokolle reicht das. Für eine neue Bus-Art (z. B. mit Taktleitung) zusätzlich einen `pixel_bus_t`-Wert und ein Backend anlegen und in `backend_new()` in [src/pixel_strip.c](src/pixel_strip.c) zuordnen.

### Bedienung

- **BOOT-Taste 3 s halten und loslassen:** Wechsel zum nächsten Protokoll der Tabelle. Das laufende Testmuster bricht sofort ab, der Strang wird kurz dunkel geschaltet.
- **BOOT-Taste 10 s halten:** gespeicherte WLAN-Zugangsdaten löschen, Access Point einschalten (der Protokollwechsel entfällt dann).
- Danach blinken alle Pixel zur Anzeige: **1 × = WS2811** (weiß über RGB), **2 × = WS2814** (über den W-Kanal).
- Das gewählte Protokoll wird im NVS gespeichert und gilt auch nach einem Neustart. Beim allerersten Start gilt `DEFAULT_PROTOCOL` aus `config.h`.

### Konfiguration (Webseite / API)

| Einstellung | Werte | NVS-Schlüssel | Standard |
|---|---|---|---|
| IC-Typ | WS2811, WS2814 | `protocol` | `DEFAULT_PROTOCOL` (WS2811) |
| IC-Modus | RGB, RGBW, W (je nach IC, teils fest) | `mode` | erster Modus des ICs |
| Farbreihenfolge | jede Anordnung von RGB bzw. RGBW; wird nur über die Funktion „Farbreihenfolge ermitteln“ gesetzt (Anzeige unter „Gerät“), IC- oder Moduswechsel setzt sie auf den Standard zurück | `order` | leer = Standard des ICs |
| Pixel-Anzahl | 1 … 3500 (`PIXEL_MAX_COUNT`) | `pixels` | `PIXEL_DEFAULT_COUNT` (3000) |
| Test-Modus | siehe [Testmodi](#testmodi) | `testmode` | `sequence` |

- Änderungen gelten sofort: das laufende Testmuster bricht ab, der Strang wird dunkel geschaltet und mit der neuen Konfiguration neu eingerichtet. Schlägt das fehl, bleibt die alte Konfiguration aktiv.
- Wechselt der IC-Typ (Webseite oder BOOT-Taste), blinkt der Strang wie oben beschrieben.
- Alle Werte liegen im NVS-Namensraum `pixeltester` und überstehen einen Neustart.

### Funktionen (Webseite / API)

**Pixel-Anzahl ermitteln:** Nur das Pixel mit der gewählten Nummer leuchtet weiß (bei RGBW über den W-Kanal, im IC-Modus W alle drei Segmente des ICs), alle anderen sind aus. Leuchtet das letzte Pixel des Streifens, ist seine Nummer die Pixel-Anzahl.

- Bedienung: Zahlenfeld mit **−** und **+** (gedrückt halten wiederholt, nach ca. 3 s in Zehnerschritten), direkte Eingabe zum Springen, darunter ein Schieberegler über den ganzen Bereich.
- Bereich: 1 … `PIXEL_MAX_COUNT` (3500), **unabhängig** von der eingestellten Pixel-Anzahl, damit auch längere Streifen gefunden werden. Dafür gibt der Tester während der Funktion immer den ganzen Bereich aus (bei 3500 Pixeln ca. 105–141 ms je Änderung).
- „Als Pixel-Anzahl übernehmen“ speichert die gefundene Nummer in der Konfiguration.
- Die Webseite sendet beim Ziehen des Schiebereglers immer nur die neueste Nummer, höchstens eine Anfrage gleichzeitig.

**Farbreihenfolge ermitteln:** Die Reihenfolge der Kanäle auf der Leitung ist je nach Streifen verschieden (RGB, GRB, BRG …; bei RGBW noch mehr Möglichkeiten, z. B. WRGB, GRBW).

- Nach „Starten“ leuchtet an den ersten 10 Pixeln (`ORDER_PIXELS`) nur der **erste Kanal auf der Leitung**, d. h. das erste Byte jedes Pixels, unabhängig von der eingestellten Reihenfolge.
- Die Webseite zeigt Schaltflächen Rot/Grün/Blau/Weiß (bei RGB ohne Weiß). Jede gewählte Farbe wird deaktiviert, dann leuchtet der nächste Kanal.
- Steht nur noch eine Farbe offen, ist das Ergebnis klar: Es wird angezeigt (z. B. **WRGB**) und **automatisch** als Farbreihenfolge gespeichert, falls es von der eingestellten abweicht. Danach zeigen alle Testmuster die Farben richtig, und der Testmodus läuft wieder. Bei einem Vertipper einfach neu starten.
- Im IC-Modus W (weiße Streifen) nicht verfügbar.

Beide Funktionen teilen sich einen Zustand: Es läuft immer höchstens eine. Der Testmodus pausiert so lange. Eine Funktion endet mit „Beenden“/„Abbrechen“, beim Start der anderen Funktion, beim Speichern einer Konfiguration, beim IC-Wechsel per BOOT-Taste und nach 10 min ohne Änderung (`FUNC_TIMEOUT_S`), falls die Seite einfach geschlossen wird.

### WLAN und Weboberfläche

**Ablauf**

| Situation | Verhalten |
|---|---|
| Kein WLAN gespeichert | Nur Access Point `PixelTester-XXXX` (offen), Webseite unter http://4.3.2.1/ |
| WLAN gespeichert | Client-Verbindung; klappt sie nicht innerhalb 20 s: Access Point an |
| Verbindung im Betrieb verloren | nach 30 s Access Point an; alle 3 min neuer Versuch (nur wenn niemand am AP verbunden ist) |
| Verbindung wieder da | Access Point aus (bzw. nach 2 min, falls gerade jemand am AP ist) |
| Neues WLAN über die Webseite | AP bleibt aktiv, Seite zeigt Ergebnis und **DHCP-IP-Adresse**; Zugangsdaten werden erst nach Erfolg gespeichert; AP geht nach 2 min oder per Knopf aus |
| Falsches Passwort / Netz nicht gefunden | Fehlermeldung auf der Seite, bisherige Zugangsdaten bleiben aktiv |

`XXXX` = letzte zwei Byte der MAC-Adresse. Die Zeiten stehen in [src/config.h](src/config.h).

**Captive Portal:** Im Access Point beantwortet ein kleiner DNS-Server alle Anfragen mit 4.3.2.1, der Webserver leitet fremde Hosts auf die Startseite um. Handys zeigen nach dem Verbinden „Im Netzwerk anmelden“ und öffnen damit die Seite (getestet mit Samsung S24, aktuelles Android).

- **Warum 4.3.2.1 statt der ESP-Standardadresse 192.168.4.1?** Mit 192.168.4.1 hat das S24 die Prüfadresse `connectivitycheck.gstatic.com` zwar beim Tester aufgelöst, die Prüfseite danach aber nie abgerufen, und es kam keine Anmeldung. Vermutlich wertet Android eine private IP-Adresse als Antwort auf seine Prüfadresse als „kein Internet“. Mit 4.3.2.1 (keine private Adresse) ruft Android `/generate_204` ab, wird umgeleitet und zeigt die Anmeldung.
- Zusätzlich verteilt der DHCP-Server die Captive-Portal-API nach RFC 8908/8910 (Option 114, `/api/captive`). Das S24 hat sie im Test nicht abgefragt, vermutlich weil Android dafür HTTPS verlangt. Sie schadet aber nicht und hilft womöglich anderen Geräten.
- Fehlersuche: `CAPTIVE_DEBUG 1` in [src/config.h](src/config.h) gibt alle DNS-Anfragen und Umleitungen im seriellen Log aus.

**Automatisch finden (mDNS):**
- Hostname `pixeltester-xxxx.local` (auch als DHCP-Hostname im Router sichtbar)
- Dienst `_pixeltester._tcp`, Port 80, TXT: `version`, `name`, `api`. Die Android-App findet den Tester damit per Network Service Discovery ohne IP-Eingabe.
- Zusätzlich `_http._tcp`.
- Hinweis: `.local`-Namen funktionieren im Browser unter Windows, macOS und iOS meist direkt, unter Android im Browser nicht immer.

**JSON-API** (Webseite und App nutzen dieselbe Schnittstelle, kein Passwort):

| Methode | Pfad | Funktion |
|---|---|---|
| GET | `/api/info` | Name, Hostname, Firmware, IC, Modus, Farbreihenfolge (`order`, `order_custom`), Pixel, laufende Funktion, Laufzeit, freier Speicher (`free_heap`, Minimum seit Start `free_heap_min`), Grund des letzten Neustarts (`reset_reason`) |
| GET | `/api/wifi/status` | Access Point, Client (SSID, IP, Signal), Test neuer Zugangsdaten |
| GET | `/api/wifi/scan` | gefundene Netze (SSID, Signal, verschlüsselt) |
| POST | `/api/wifi/connect` | `{"ssid": "...", "password": "..."}`: neue Zugangsdaten testen |
| POST | `/api/wifi/ap_off` | Access Point sofort abschalten (nur wenn als Client verbunden) |
| POST | `/api/wifi/forget` | Zugangsdaten löschen, nur noch Access Point |
| GET | `/api/config` | IC-Typ, Modus, Farbreihenfolge (`order` = wirksam, `order_default`, `order_custom`), Pixelanzahl, Testmodus, Geschwindigkeit (`speed_hz`), Helligkeit (`brightness`, Prozent) und die Auswahlmöglichkeiten (`options`, je IC auch `orders` = Standard je Modus) |
| POST | `/api/config` | `{"ic", "mode", "order", "pixel_count", "test_mode", "speed_hz", "brightness"}`, alle Felder optional; `"order": ""` = Standard des ICs; `speed_hz` 0.5 … 6 in Schritten von 0.5; `brightness` 10 … 100 in Schritten von 5; ungültige Werte → 400 mit Meldung |
| GET | `/api/functions` | Zustand: `active` (`none`/`locate`/`order`), `locate` {pixel, max, pixel_count}, `order` {channel, channels, available, pixels, ic, mode, current} |
| POST | `/api/functions/locate` | `{"pixel": n}`: nur Pixel n (1 … 3500) leuchtet, `0` beendet die Funktion |
| POST | `/api/functions/order` | `{"channel": k}`: nur Kanal k (1 … 3 bzw. 4) leuchtet an den ersten 10 Pixeln, `0` beendet; im IC-Modus W 409 |
| POST | `/api/functions/stop` | laufende Funktion beenden |
| GET | `/api/captive` | Captive-Portal-API nach RFC 8908 (`application/captive+json`) |

Beispiel `GET /api/config`:

```json
{"ic":"WS2814","mode":"RGBW","order":"GRBW","order_default":"RGBW","order_custom":true,"pixel_count":3000,"test_mode":"sequence","speed_hz":2,"brightness":25,
 "options":{"pixel_count_max":3500,"speed_hz_min":0.5,"speed_hz_max":6,"speed_hz_step":0.5,"brightness_min":10,"brightness_max":100,"brightness_step":5,
  "ics":[{"name":"WS2811","orders":{"RGB":"RGB","W":"RGB"},"modes":["RGB","W"]},{"name":"WS2814","orders":{"RGBW":"RGBW"},"modes":["RGBW"]}],
  "test_modes":[{"id":"sequence","name":"…","modes":["RGB","RGBW","W"]},{"id":"colors","name":"…","modes":["RGB","RGBW"]}, …]}}
```

Wird beim POST nur `ic` geändert, wählt der Tester den Standardmodus und die Standard-Reihenfolge des neuen ICs (ebenso bei einem Moduswechsel ohne `order`). Eine Reihenfolge gleich dem Standard wird als „Standard“ gespeichert. Die App kann die Auswahllisten vollständig aus `options` aufbauen.

**Webseite:** liegt in `data/` und wird als LittleFS-Image in die Partition `storage` geschrieben. Sie lässt sich unabhängig von der Firmware aktualisieren. Fehlt das Dateisystem, zeigt der Tester eine Ersatzseite mit Hinweis.

### Bauen, Flashen, Monitor

```
pio run                  Firmware bauen
pio run -t upload        Firmware flashen
pio run -t uploadfs      Webseite (data/) ins Dateisystem schreiben
pio device monitor       serielle Ausgabe
```

Nach einer Änderung der Partitionstabelle Firmware **und** Dateisystem neu flashen.

Nach Änderungen an `sdkconfig.defaults` die erzeugte `sdkconfig.esp32-s3` und den Ordner `.pio/build` löschen, sonst übernimmt PlatformIO die Änderungen nicht bzw. bricht mit „Couldn't find target config“ ab.

Abstürze: Hängt ein Kern länger als 5 s, startet der Task-Watchdog das Board neu (`CONFIG_ESP_TASK_WDT_PANIC`). Unter „Gerät“ steht der Grund des letzten Neustarts (auch im seriellen Log: „Letzter Neustart: …“). „Unterspannung (Brownout)“ deutet auf das Netzteil, z. B. wenn Strang und ESP bei hoher Helligkeit am selben Netzteil hängen. Sinkt „Freier Speicher (min.)“ mit der Zeit immer weiter, fehlt irgendwo Speicher (Leck).

### Testmodi

Die **Geschwindigkeit** (Konfiguration, 0,5 – 6 Hz = Schritte pro Sekunde, Standard 2 Hz) gilt für „Farbwechsel“, „Farbmuster wandernd“ und das Weiß-Lauflicht, auch im Ablauf bei weißen Streifen. Vollfarben im Ablauf, Zählmuster, Lauflicht und Regenbogen behalten ihre festen Zeiten.

Die **Helligkeit** (Konfiguration, 10 – 100 %, Standard 25 %) gilt für alle Testmuster und die Funktionen; die Board-LED hat ihre eigene feste Helligkeit (`STATUS_LED_BRIGHTNESS`). Bei vielen Pixeln und hoher Helligkeit auf das Netzteil achten: 3000 RGBW-Pixel in Weiß ziehen bei 100 % etwa das Vierfache des Stroms bei 25 %.

| ID | Name | IC-Modi | Ablauf (Endlosschleife) |
|---|---|---|---|
| `sequence` | Ablauf | alle | RGB/RGBW: Vollfarben → Zählmuster → Lauflicht → Regenbogen. W: Weiß-Lauflicht (3 Runden) → Zählmuster → Lauflicht |
| `colors` | Farbwechsel R/G/B/W | RGB, RGBW | nur die Vollfarben, eine Farbe je Schritt (Geschwindigkeit einstellbar, 0,5 – 6 Hz); die RGB-LED auf dem Board zeigt die Farbe mit (W-Kanal als Weiß) |
| `chase` | Lauflicht | alle | nur das Lauflicht: ein weißer Block läuft in ca. 100 Schritten zu 120 ms (`TEST_CHASE_STEP_MS`) über den Strang, ein Durchlauf dauert unabhängig von der Pixelanzahl ca. 12 s (Block = Pixelanzahl / 100, bei weniger als 150 Pixeln 1 Pixel) |
| `walk` | Farbmuster wandernd (R-G-B-W) | RGB, RGBW | Blöcke aus je 5 Pixeln (`TEST_WALK_BLOCK`): Pixel 1–5 rot, 6–10 grün, 11–15 blau, 16–20 weiß, dann wieder rot …; das Muster rückt je Schritt um ein Pixel weiter (Geschwindigkeit einstellbar, 0,5 – 6 Hz, Standard 2 Hz = alle 0,5 s), jedes Pixel wechselt also nur alle 5 Schritte die Farbe. Weiß über den W-Kanal im RGBW-Modus. Die RGB-LED auf dem Board zeigt dabei die Farbe von Pixel 1 (`STATUS_LED_GPIO`, Standard 48; bei manchen Nachbauten muss dafür die Lötbrücke „RGB“ geschlossen sein) |
| `rainbow` | Regenbogen | RGB, RGBW | nur der Regenbogen, läuft ohne Sprung weiter; ein Farbumlauf dauert ca. 7,7 s (`TEST_RAINBOW_MS_PER_STEP`), unabhängig von der Pixelanzahl |
| `white` | Weiß-Lauflicht (Segment 1-2-3) | W | an allen ICs leuchtet erst Segment 1, dann 2, dann 3, ein Segment je Schritt (Geschwindigkeit einstellbar, 0,5 – 6 Hz); wirkt wie ein einfaches Lauflicht |

Testmodi, die im gewählten IC-Modus keinen Sinn ergeben, bietet die Webseite nicht an; die API lehnt sie ab. Wechselt der IC-Modus und der bisherige Testmodus passt nicht, gilt `sequence`.

Bausteine:

1. **Vollfarben** Rot, Grün, Blau, Weiß (RGB) und bei RGBW zusätzlich **Weiß (nur W-Kanal)**: prüft alle Kanäle und die Farbreihenfolge
2. **Zählmuster:** jedes 10. Pixel weiß, jedes 100. rot, jedes 1000. blau, letztes Pixel grün. Im IC-Modus W entspricht das den Segmenten: 10. IC alle drei, 100. nur Segment 1, 1000. nur Segment 3, letzter nur Segment 2
3. **Lauflicht:** Block aus 30 Pixeln läuft einmal über den ganzen Strang
4. **Regenbogen:** 100 Frames
5. **Weiß-Lauflicht:** Segment 1, 2, 3 nacheinander (nur IC-Modus W)

Die gemessene Frame-Zeit wird alle 5 s im seriellen Monitor ausgegeben (erwartet bei 3000 Pixeln: ca. 90 ms bei WS2811, ca. 121 ms bei WS2814; bei 3500 Pixeln ca. 105 bzw. 141 ms).

### Treiber-Details

- `resolution_hz` = 40 MHz (25 ns/Tick). Alle Zeiten der Protokolltabelle sind Vielfache von 25 ns und werden damit exakt erzeugt. Die tatsächlichen Tick-Werte stehen beim Start im Log.
- DMA-Puffer: 1024 RMT-Symbole (4 kB). Der Encoder füllt ihn blockweise nach, es wird kein vollständig kodierter Frame im RAM gehalten.
- Reset: Low-Pegel als eigenes RMT-Symbol am Frame-Ende.
- `pixel_strip_show()` wartet, bis der Frame inkl. Reset gesendet ist. Erst danach darf der Pixelpuffer wieder geändert werden.
- Beim Protokollwechsel wird das alte Backend zuerst freigegeben, weil auf dem S3 nur ein RMT-Kanal (TX 3) DMA kann.
- Pixelpuffer: höchstens 3500 × 3 Byte = 10,5 kB (RGB) bzw. 3500 × 4 Byte = 14 kB (RGBW), zur Laufzeit reserviert (taucht daher nicht in der RAM-Angabe des Builds auf).

### WS2814 laut Datenblatt

Quelle: WS2814-Datenblatt (WorldSemi/Superlighting, V1.4 vom 26.07.2022).

| Parameter | Wert |
|---|---|
| T0H | 220–380 ns |
| T1H | 580 ns – 1 µs |
| T0L, T1L | je 580 ns – 1 µs |
| Bitdauer (T0H+T0L, T1H+T1L) | ≥ 1,25 µs |
| Reset | > 280 µs |
| Datenreihenfolge | RGBW, MSB zuerst |
| Eingangspegel High (VIH) | ≥ 0,7 × VDD, also ca. 3,5 V bei 5 V: **Pegelwandler nötig**, 3,3 V reichen nicht |
| VDD des Chips | 3,7–5,3 V, im Strip über Vorwiderstand aus 12 V/24 V erzeugt |
| Dateneingänge | DIN1 (Daten) und DIN2 (Backup) |
| DIN2/BIN am Strip-Anfang | **nicht beschalten**, auch nicht auf GND legen: Der Tester speist nur DIN1 |

Im Applikationsschaltbild des Datenblatts sitzt zwischen Controller und DIN1 ein 100-Ω-Serienwiderstand.

---

## Vorüberlegungen

### 1. Rechnung zum WS2811-Protokoll (800 kHz)

| Größe | Wert |
|---|---|
| Bitdauer | 1 / 800 kHz = 1,25 µs |
| Bits pro Pixel | 24 (RGB, je 8 Bit) |
| Zeit pro Pixel | 24 × 1,25 µs = **30 µs** |
| 3000 Pixel | 3000 × 30 µs = **90 ms** |
| Reset/Latch | ≥ 50 µs (je nach Charge bis ca. 280 µs) |
| **Max. Bildrate an einem Ausgang** | **ca. 11 fps** |

Die Grenze setzt das Protokoll, nicht der Controller. Für einen Tester (Farben durchschalten, Lauflicht, Adressprüfung) reichen 11 fps völlig.

Der veraltete Low-Speed-Modus des WS2811 (400 kHz) wird nicht unterstützt.

Zum Vergleich, falls später doch mehrere Ausgänge nötig sind:

| Ausgänge | Pixel pro Ausgang | Frame-Zeit | max. fps |
|---|---|---|---|
| 1 | 3000 | 90 ms | ~11 |
| 2 | 1500 | 45 ms | ~22 |
| 4 | 750 | 22,5 ms | ~44 |
| 8 | 375 | 11,3 ms | ~88 |

### 2. WS2811-Timing (Datenblatt, Fast-Mode)

| Parameter | Sollwert | Toleranz |
|---|---|---|
| T0H („0“, High) | 250 ns | ±150 ns |
| T0L („0“, Low) | 1000 ns | ±150 ns |
| T1H („1“, High) | 600 ns | ±150 ns |
| T1L („1“, Low) | 650 ns | ±150 ns |

### 3. Ausgabe per SPI: 3-Bit- vs. 4-Bit-Kodierung

Bei SPI wird jedes WS2811-Bit durch mehrere SPI-Bits nachgebildet:

| | 3 Bit @ 2,4 MHz (417 ns/SPI-Bit) | 4 Bit @ 3,2 MHz (312,5 ns/SPI-Bit) |
|---|---|---|
| „0“ | `100`: T0H = **417 ns** | `1000`: T0H = **312 ns** |
| „1“ | `110`: T1H = **833 ns** | `1100`: T1H = **625 ns** (oder `1110` = 937 ns) |
| Puffer für 3000 Pixel | 27 kB | 36 kB |

- **4 Bit** trifft das WS2811-Timing fast genau und erlaubt die Wahl des Verhältnisses von High- zu Low-Zeit (`1100` / `1110`).
- **3 Bit** liegt mit 417 ns bei der „0“ knapp außerhalb der Toleranz (das passt eher zum WS2812-Timing). Es funktioniert in der Praxis meist trotzdem, ist aber ein Kompromiss.
- **Begrenzung (geprüft):** Ein SPI-DMA-Transfer ist bei **C6 und S3** auf 2¹⁸ Bit = **32.768 Byte** begrenzt (`SPI_LL_DMA_MAX_BIT_LEN (1 << 18)`, „reg len: 18 bits“, siehe [Quellen](#quellen)). Die 4-Bit-Kodierung (36 kB) passt bei 3000 Pixeln also **nicht** in einen Transfer, die 3-Bit-Kodierung (27 kB) schon. Den Frame aufzuteilen ist riskant, weil jede Lücke zwischen zwei Transaktionen ein ungewolltes Latch auslösen kann.
- Achtung: `spi_bus_config_t::max_transfer_sz` ist mit DMA standardmäßig nur **4092 Byte** und muss für große Frames explizit hochgesetzt werden.

### 4. Vergleich ESP32-C6 vs. ESP32-S3

| | ESP32-C6 | ESP32-S3 |
|---|---|---|
| CPU | 1 Kern, RISC-V, 160 MHz | 2 Kerne, Xtensa, 240 MHz |
| RMT-Kanäle | 4 (2 TX, 2 RX) | 8 (4 TX, 4 RX) |
| RMT mit DMA | **nein** (`SOC_RMT_SUPPORT_DMA` nicht definiert) | **ja, nur TX-Kanal 3** (und RX-Kanal 3 bzw. physikalisch 7) |
| RMT-Speicher ohne DMA | 48 Worte (= 48 Symbole) pro Kanal | 48 Worte (= 48 Symbole) pro Kanal |
| RMT-Takt (Standard) | PLL_F80M, fest 80 MHz | APB, 80 MHz im Normalbetrieb |
| Freie SPI-Busse | 1 (SPI2) | 2 (SPI2, SPI3) |
| Parallele Ausgabe | PARLIO (bis 16 Leitungen) | LCD_CAM i80 (8/16 Leitungen) |
| RAM | 512 kB | 512 kB, optional 2–8 MB PSRAM |
| Funk | WLAN 6, BLE 5, Thread/Zigbee | WLAN 4, BLE 5 |

Möglichkeiten für 3000 Pixel an einem Ausgang:

| Variante | Bewertung |
|---|---|
| C6, SPI + DMA, 3 Bit | Machbar, Timing aber nur ein Kompromiss |
| C6, SPI + DMA, 4 Bit | Überschreitet das SPI-Transferlimit |
| C6, RMT ohne DMA | Nur 48 Symbole Puffer, Nachladen per Interrupt, Glitches bei aktivem WLAN möglich |
| S3, 2 × SPI, je 1500 Pixel, 4 Bit | Machbar, braucht aber zwei Ausgänge |
| **S3, RMT + DMA** | **Exaktes Timing, ein Ausgang, robust → gewählt** |

### 5. Warum RMT mit DMA auf dem S3

- RMT erzeugt die Pulse direkt in Hardware. Die Auflösung ergibt sich aus Taktquelle ÷ Teiler (1…256): bei 80 MHz und Teiler 1 sind das **12,5 ns**. Es ist keine Bit-Kodierung nötig, und T0H/T1H lassen sich **exakt nach Datenblatt** einstellen (z. B. 250 ns / 600 ns). Das Timing ist bei Bedarf auch für andere Chip-Varianten anpassbar.
  - Empfehlung: `resolution_hz = 40 MHz` (25 ns) oder `80 MHz` (12,5 ns). Bei den oft verwendeten 10 MHz (100 ns) würde T0H auf 200 oder 300 ns gerundet.
- Durch DMA bleibt die Ausgabe auch bei 3000 Pixeln und aktivem WLAN unterbrechungsfrei. Ohne DMA hätte ein Kanal nur 48 Symbole Speicher (= 2 Pixel) und müsste ständig per Interrupt nachgeladen werden.
- DMA kann auf dem S3 **nur TX-Kanal 3** (`rmt_ll.h`: „only TX channel 3 has DMA ability“). Der Treiber wählt diesen Kanal bei `with_dma = true` automatisch. Für einen Tester mit einem Ausgang ist das kein Problem; es gibt aber nur **einen** RMT-Ausgang mit DMA.
- Durch die zwei Kerne kann WLAN/Webinterface auf einem Kern laufen und die Pixelausgabe auf dem anderen.
- Die Espressif-Komponente `led_strip` unterstützt das direkt (RMT-Backend mit `with_dma = true`).

### 6. Speicherbedarf

- Pixelpuffer: 3000 × 3 Byte = **9 kB**
- RMT-DMA-Puffer: Die Pixel werden vom Encoder blockweise umgesetzt, es ist kein vollständig vorkodierter Frame nötig. Der Speicherbedarf ist für den S3 unkritisch.

---

## Hardware-Hinweise

![Anschluss: ESP32-S3-DevKitC-1, Pegelwandler SN74AHCT1G125 und Pixel-Streifen](docs/schaltung.svg)

Schaltungsskizze: GPIO 18 (J1-11) → Pegelwandler SN74AHCT1G125 (versorgt mit 5 V vom Board, J1-21) → 33–100 Ω → DIN des Streifens. Der Streifen hat ein eigenes Netzteil, die Masse von Board, Pegelwandler, Streifen und Netzteil ist verbunden.

- **Pegelwandler:** Der ESP32 liefert 3,3 V, die Datenleitung der Pixel braucht 5 V. Vorgesehen ist ein Pegelwandler (z. B. 74HCT245 / 74AHCT125) oder bei langen Leitungen ein RS485-Treiber.
- **Serienwiderstand** (ca. 33–100 Ω) in der Datenleitung nahe am Treiber.
- **Stromversorgung** der Pixel separat auslegen. WS2811-Pixel laufen meist mit 12 V; bei 3000 Pixeln entstehen erhebliche Ströme, daher Einspeisung an mehreren Punkten vorsehen.
- Das Timing mit dem Oszilloskop prüfen.

## Offene Punkte

- [x] SPI-Transferlimit verifiziert (32 kB, C6 und S3)
- [x] RMT-DMA auf dem S3 verifiziert (nur TX-Kanal 3), auf dem C6 nicht vorhanden
- [ ] Bedienung: Taster/Display vs. Webinterface über WLAN
- [x] Erste Testmodi umgesetzt (Vollfarben, Zählmuster, Lauflicht, Regenbogen)
- [x] WS2814 (RGBW) ergänzt, Protokollwechsel per BOOT-Taste (3 s)
- [x] Hardwaretest mit ca. 50 Pixeln (06.12.2026): WS2811 und WS2814 funktionieren, Umschaltung per Taster und alle Testszenen ok
- [x] Hardwaretest mit 3000 Pixeln (07.12.2026): funktioniert, Limit daraufhin auf 3500 angehoben
- [ ] Hardwaretest mit 3500 Pixeln
- [ ] Weitere Protokolle (z. B. WS2812B, SK6812, WS2815, APA102 …)
- [x] WLAN: Access Point, Client, Ausweichen auf AP, Captive Portal, mDNS, JSON-API, Webseite (v0.2.0)
- [x] WLAN-Funktionen getestet (06.12.2026, Samsung S24): Umstellung auf Client, IP-Anzeige, `.local`, Captive Portal (nach Umstellung auf AP-Adresse 4.3.2.1)
- [x] Konfigurationsseite: IC-Typ, IC-Modus, Pixelanzahl, Testmodus inkl. neuem Modus „Farbmuster wandernd“ (v0.3.0)
- [ ] Konfigurationsseite auf dem Gerät testen
- [x] IC-Modus W für weiße Streifen (WS2811), Testmodi Regenbogen und Weiß-Lauflicht (v0.3.1)
- [x] Funktionen „Pixel-Anzahl ermitteln“ und „Farbreihenfolge ermitteln“ (v0.4.0)
- [x] Ermittelte Farbreihenfolge wird automatisch gespeichert, Anzeige unter „Gerät“ (v0.4.0)
- [x] RGB-LED auf dem Board zeigt beim Farbmuster wandernd die Farbe von Pixel 1 (v0.4.0)
- [x] Geschwindigkeit für Farbmuster wandernd und Weiß-Lauflicht einstellbar, 0,5 – 4 Hz (v0.4.1)
- [x] Geschwindigkeit bis 6 Hz, gilt auch für den Farbwechsel (v0.4.2)
- [x] Helligkeit einstellbar, 10 – 100 % (v0.4.2)
- [x] Lauflicht und Regenbogen bei kurzen Strängen gleich schnell wie bei langen, Board-LED auch beim Farbwechsel, Watchdog startet bei Hängern neu, letzter Neustart-Grund unter „Gerät“ (v0.4.3)
- [ ] Weitere Konfigurationsfunktionen (folgen)
- [ ] Android-App
- [ ] Firmware-Update über WLAN (OTA, Partitionen sind vorbereitet)
- [ ] Pegelwandler: BSS138-Modul für erste Tests, für das fertige Gerät 74AHCT125
- [ ] Weitere Funktionen und Testmodi
- [ ] Timing am echten Strang mit dem Oszilloskop prüfen

## Quellen

Geprüft am 04.12.2026 anhand von ESP-IDF **v5.3**:

- SPI-Limit S3: [hal/esp32s3/include/hal/spi_ll.h](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/hal/esp32s3/include/hal/spi_ll.h) (`SPI_LL_DMA_MAX_BIT_LEN (1 << 18)`)
- SPI-Limit C6: [hal/esp32c6/include/hal/spi_ll.h](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/hal/esp32c6/include/hal/spi_ll.h) (gleicher Wert)
- SPI-Master-Doku (S3): [spi_master.html](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32s3/api-reference/peripherals/spi_master.html) (ohne DMA max. 64 Byte, `max_transfer_sz`)
- RMT-Fähigkeiten: [soc_caps.h S3](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/soc/esp32s3/include/soc/soc_caps.h), [soc_caps.h C6](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/soc/esp32c6/include/soc/soc_caps.h)
- RMT-DMA nur auf TX-Kanal 3: [hal/esp32s3/include/hal/rmt_ll.h](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/hal/esp32s3/include/hal/rmt_ll.h), [esp_driver_rmt/src/rmt_tx.c](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/esp_driver_rmt/src/rmt_tx.c) („Only the last channel has the DMA capability“)
- RMT-Taktquellen: [clk_tree_defs.h S3](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/soc/esp32s3/include/soc/clk_tree_defs.h), [clk_tree_defs.h C6](https://raw.githubusercontent.com/espressif/esp-idf/v5.3/components/soc/esp32c6/include/soc/clk_tree_defs.h)
- RMT-Doku: [S3](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32s3/api-reference/peripherals/rmt.html), [C6](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32c6/api-reference/peripherals/rmt.html)

Hinweis: Die 80 MHz für den APB-Takt des S3 stehen nicht in den Headern (dort: „highly dependent on the CPU_CLK source“). 80 MHz gelten bei normalem Betrieb mit PLL; der RMT-Treiber hält bei aktivem Power-Management dafür einen PM-Lock.

## Lizenz

MIT, siehe [LICENSE](LICENSE).
