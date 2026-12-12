#include "web_server.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "config.h"
#include "tester.h"
#include "wifi_mgr.h"

static const char *TAG = "web";

#define MAX_BODY      1024
#define SCAN_MAX      20

static bool s_fs_ok;

// Ersatzseite, falls das Dateisystem (Webseite) noch nicht hochgeladen ist
static const char FALLBACK_HTML[] =
    "<!DOCTYPE html><html lang=\"de\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Pixel Tester</title></head><body style=\"font-family:sans-serif\">"
    "<h1>Pixel Tester</h1>"
    "<p>Die Webseite ist noch nicht im Dateisystem.</p>"
    "<p>Hochladen mit <code>pio run -t uploadfs</code>.</p>"
    "<p>Die API ist trotzdem erreichbar: <a href=\"/api/info\">/api/info</a>, "
    "<a href=\"/api/wifi/status\">/api/wifi/status</a></p>"
    "</body></html>";

// ---------------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------------

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!s) {
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, s);
    free(s);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "error", msg);
    return send_json(req, r);
}

static esp_err_t send_ok(httpd_req_t *req)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r);
}

// Liest den Body als JSON. NULL bei Fehler.
static cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > MAX_BODY) {
        return NULL;
    }
    char *buf = malloc(req->content_len + 1);
    if (!buf) {
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        got += r;
    }
    buf[got] = '\0';
    cJSON *json = cJSON_Parse(buf);
    free(buf);
    return json;
}

static const char *json_str(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static const char *test_state_name(wifi_test_state_t s)
{
    switch (s) {
    case WIFI_TEST_CONNECTING: return "connecting";
    case WIFI_TEST_OK:         return "ok";
    case WIFI_TEST_FAILED:     return "failed";
    default:                   return "idle";
    }
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

// Wirksame Farbreihenfolge (eigene oder Standard des ICs), auch für eine
// gerade gespeicherte, vom Tester noch nicht übernommene Konfiguration
static const char *effective_order(const tester_config_t *c)
{
    return c->order[0] ? c->order : c->protocol->order[c->mode];
}

// Grund des letzten Neustarts, zur Fehlersuche bei Abstürzen
static const char *reset_reason_text(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "Einschalten oder Reset-Taste";   // EN-Taste zählt beim S3 als Einschalten
    case ESP_RST_SW:        return "Neustart durch Software";
    case ESP_RST_PANIC:     return "Absturz (Fehler im Programm)";
    case ESP_RST_INT_WDT:   return "Watchdog (Interrupt)";
    case ESP_RST_TASK_WDT:  return "Watchdog (Task hing)";
    case ESP_RST_WDT:       return "Watchdog";
    case ESP_RST_BROWNOUT:  return "Unterspannung (Brownout)";
    case ESP_RST_DEEPSLEEP: return "Aufwachen";
    case ESP_RST_USB:       return "USB";
    default:                return "unbekannt";
    }
}

static esp_err_t api_info(httpd_req_t *req)
{
    char host[48];
    snprintf(host, sizeof(host), "%s.local", wifi_mgr_hostname());
    tester_config_t tc;
    tester_get_config(&tc);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "name", wifi_mgr_device_name());
    cJSON_AddStringToObject(r, "hostname", host);
    cJSON_AddStringToObject(r, "version", FW_VERSION);
    cJSON_AddStringToObject(r, "idf", esp_get_idf_version());
    cJSON_AddStringToObject(r, "protocol", tc.protocol->name);
    cJSON_AddStringToObject(r, "mode", pixel_mode_name(tc.mode));
    cJSON_AddStringToObject(r, "order", effective_order(&tc));
    cJSON_AddBoolToObject(r, "order_custom", tc.order[0] != 0);
    cJSON_AddNumberToObject(r, "pixel_count", tc.pixel_count);
    cJSON_AddStringToObject(r, "test_mode", test_mode_id(tc.test_mode));
    cJSON_AddNumberToObject(r, "speed_hz", tc.speed_x10 / 10.0);
    cJSON_AddNumberToObject(r, "brightness", tc.brightness);
    tester_func_state_t fs;
    tester_func_get(&fs);
    cJSON_AddStringToObject(r, "function", fs.func == TESTER_FUNC_LOCATE ? "locate"
                                           : fs.func == TESTER_FUNC_ORDER ? "order" : "none");
    cJSON_AddNumberToObject(r, "pixel_gpio", PIXEL_GPIO);
    cJSON_AddNumberToObject(r, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(r, "free_heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(r, "free_heap_min", esp_get_minimum_free_heap_size());
    cJSON_AddStringToObject(r, "reset_reason", reset_reason_text());
    cJSON_AddBoolToObject(r, "fs_ok", s_fs_ok);
    return send_json(req, r);
}

static esp_err_t api_wifi_status(httpd_req_t *req)
{
    wifi_status_t st;
    wifi_mgr_get_status(&st);
    char host[48];
    snprintf(host, sizeof(host), "%s.local", st.hostname);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "hostname", host);

    cJSON *ap = cJSON_AddObjectToObject(r, "ap");
    cJSON_AddBoolToObject(ap, "active", st.ap_active);
    cJSON_AddStringToObject(ap, "ssid", st.ap_ssid);
    cJSON_AddStringToObject(ap, "ip", st.ap_ip);
    cJSON_AddNumberToObject(ap, "clients", st.ap_clients);
    cJSON_AddNumberToObject(ap, "off_in_s", st.ap_off_in_s);

    cJSON *sta = cJSON_AddObjectToObject(r, "sta");
    cJSON_AddBoolToObject(sta, "configured", st.sta_configured);
    cJSON_AddStringToObject(sta, "ssid", st.sta_ssid);
    cJSON_AddBoolToObject(sta, "connected", st.sta_connected);
    cJSON_AddStringToObject(sta, "ip", st.sta_ip);
    cJSON_AddNumberToObject(sta, "rssi", st.sta_rssi);

    cJSON *test = cJSON_AddObjectToObject(r, "test");
    cJSON_AddStringToObject(test, "state", test_state_name(st.test_state));
    cJSON_AddStringToObject(test, "ssid", st.test_ssid);
    cJSON_AddStringToObject(test, "error", st.test_error);

    return send_json(req, r);
}

static esp_err_t api_wifi_scan(httpd_req_t *req)
{
    wifi_scan_entry_t *list = calloc(SCAN_MAX, sizeof(*list));
    if (!list) {
        return send_error(req, "500 Internal Server Error", "kein Speicher");
    }
    size_t n = 0;
    esp_err_t err = wifi_mgr_scan(list, SCAN_MAX, &n);
    if (err != ESP_OK) {
        free(list);
        return send_error(req, "503 Service Unavailable",
                          "Suche gerade nicht möglich, bitte gleich nochmal versuchen");
    }
    cJSON *r = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(r, "networks");
    for (size_t i = 0; i < n; i++) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "ssid", list[i].ssid);
        cJSON_AddNumberToObject(e, "rssi", list[i].rssi);
        cJSON_AddBoolToObject(e, "secure", list[i].secure);
        cJSON_AddItemToArray(arr, e);
    }
    free(list);
    return send_json(req, r);
}

static esp_err_t api_wifi_connect(httpd_req_t *req)
{
    cJSON *body = read_json(req);
    if (!body) {
        return send_error(req, "400 Bad Request", "ungültiges JSON");
    }
    const char *ssid = json_str(body, "ssid");
    const char *pass = json_str(body, "password");
    esp_err_t err = wifi_mgr_connect(ssid, pass);
    cJSON_Delete(body);
    if (err == ESP_ERR_INVALID_ARG) {
        return send_error(req, "400 Bad Request",
                          "SSID 1–32 Zeichen, Passwort leer oder 8–64 Zeichen");
    }
    if (err != ESP_OK) {
        return send_error(req, "503 Service Unavailable", "WLAN beschäftigt");
    }
    httpd_resp_set_status(req, "202 Accepted");
    return send_ok(req);
}

static esp_err_t api_wifi_ap_off(httpd_req_t *req)
{
    if (wifi_mgr_ap_off() != ESP_OK) {
        return send_error(req, "409 Conflict", "nicht als Client verbunden");
    }
    return send_ok(req);
}

static esp_err_t api_wifi_forget(httpd_req_t *req)
{
    if (wifi_mgr_forget() != ESP_OK) {
        return send_error(req, "503 Service Unavailable", "WLAN beschäftigt");
    }
    return send_ok(req);
}

// ---------------------------------------------------------------------------
// Konfiguration des Testers
// ---------------------------------------------------------------------------

static cJSON *config_json(void)
{
    tester_config_t c;
    tester_get_config(&c);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "ic", c.protocol->name);
    cJSON_AddStringToObject(r, "mode", pixel_mode_name(c.mode));
    cJSON_AddStringToObject(r, "order", effective_order(&c));      // wirksam
    cJSON_AddStringToObject(r, "order_default", c.protocol->order[c.mode]);
    cJSON_AddBoolToObject(r, "order_custom", c.order[0] != 0);
    cJSON_AddNumberToObject(r, "pixel_count", c.pixel_count);
    cJSON_AddStringToObject(r, "test_mode", test_mode_id(c.test_mode));
    cJSON_AddNumberToObject(r, "speed_hz", c.speed_x10 / 10.0);
    cJSON_AddNumberToObject(r, "brightness", c.brightness);

    // Auswahlmöglichkeiten für Webseite/App
    cJSON *opt = cJSON_AddObjectToObject(r, "options");
    cJSON_AddNumberToObject(opt, "pixel_count_max", PIXEL_MAX_COUNT);
    cJSON_AddNumberToObject(opt, "speed_hz_min", TEST_SPEED_MIN_X10 / 10.0);
    cJSON_AddNumberToObject(opt, "speed_hz_max", TEST_SPEED_MAX_X10 / 10.0);
    cJSON_AddNumberToObject(opt, "speed_hz_step", TEST_SPEED_STEP_X10 / 10.0);
    cJSON_AddNumberToObject(opt, "brightness_min", TEST_BRIGHTNESS_MIN);
    cJSON_AddNumberToObject(opt, "brightness_max", TEST_BRIGHTNESS_MAX);
    cJSON_AddNumberToObject(opt, "brightness_step", TEST_BRIGHTNESS_STEP);
    cJSON *ics = cJSON_AddArrayToObject(opt, "ics");
    for (size_t i = 0; i < pixel_protocol_count; i++) {
        const pixel_protocol_t *p = &pixel_protocols[i];
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "name", p->name);
        cJSON *defs = cJSON_AddObjectToObject(e, "orders");   // Standard je Modus
        for (int m = 0; m < PIXEL_MODE_COUNT; m++) {
            if (pixel_protocol_supports(p, (pixel_mode_t)m)) {
                cJSON_AddStringToObject(defs, pixel_mode_name((pixel_mode_t)m), p->order[m]);
            }
        }
        cJSON *modes = cJSON_AddArrayToObject(e, "modes");
        for (int m = 0; m < PIXEL_MODE_COUNT; m++) {
            if (pixel_protocol_supports(p, (pixel_mode_t)m)) {
                cJSON_AddItemToArray(modes, cJSON_CreateString(pixel_mode_name((pixel_mode_t)m)));
            }
        }
        cJSON_AddItemToArray(ics, e);
    }
    cJSON *tms = cJSON_AddArrayToObject(opt, "test_modes");
    for (int t = 0; t < TEST_MODE_COUNT; t++) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "id", test_mode_id((test_mode_t)t));
        cJSON_AddStringToObject(e, "name", test_mode_label((test_mode_t)t));
        cJSON *modes = cJSON_AddArrayToObject(e, "modes");   // IC-Modi, in denen er läuft
        for (int m = 0; m < PIXEL_MODE_COUNT; m++) {
            if (test_mode_supports((test_mode_t)t, (pixel_mode_t)m)) {
                cJSON_AddItemToArray(modes, cJSON_CreateString(pixel_mode_name((pixel_mode_t)m)));
            }
        }
        cJSON_AddItemToArray(tms, e);
    }
    return r;
}

static esp_err_t api_config_get(httpd_req_t *req)
{
    return send_json(req, config_json());
}

// POST /api/config: alle Felder optional, fehlende bleiben unverändert.
// Wird nur der IC-Typ geändert, gilt dessen Standardmodus und -reihenfolge.
// "order": eigene Farbreihenfolge (z. B. "WRGB"), "" = Standard des ICs.
static esp_err_t api_config_post(httpd_req_t *req)
{
    cJSON *body = read_json(req);
    if (!body) {
        return send_error(req, "400 Bad Request", "ungültiges JSON");
    }
    tester_config_t c;
    tester_get_config(&c);
    const pixel_protocol_t *old_protocol = c.protocol;
    const pixel_mode_t old_mode = c.mode;
    const char *msg = NULL;

    const char *ic = json_str(body, "ic");
    if (ic) {
        const pixel_protocol_t *p = pixel_protocol_find(ic);
        if (!p) {
            msg = "unbekannter IC-Typ";
        } else if (p != c.protocol) {
            c.protocol = p;
            c.mode = pixel_protocol_default_mode(p);
        }
    }
    const char *mode = json_str(body, "mode");
    if (!msg && mode) {
        pixel_mode_t m;
        if (!pixel_mode_from_name(mode, &m)) {
            msg = "unbekannter Modus";
        } else if (!pixel_protocol_supports(c.protocol, m)) {
            msg = "Modus wird von diesem IC-Typ nicht unterstützt";
        } else {
            c.mode = m;
        }
    }
    const cJSON *cnt = cJSON_GetObjectItemCaseSensitive(body, "pixel_count");
    if (!msg && cnt) {
        if (!cJSON_IsNumber(cnt) || cnt->valuedouble < 1 || cnt->valuedouble > PIXEL_MAX_COUNT
            || cnt->valuedouble != (int)cnt->valuedouble) {
            msg = "Pixelanzahl ungültig";
        } else {
            c.pixel_count = (uint16_t)cnt->valueint;
        }
    }
    const char *tm = json_str(body, "test_mode");
    if (!msg && tm) {
        test_mode_t t;
        if (!test_mode_from_id(tm, &t)) {
            msg = "unbekannter Testmodus";
        } else if (!test_mode_supports(t, c.mode)) {
            msg = "Testmodus passt nicht zum IC-Modus";
        } else {
            c.test_mode = t;
        }
    } else if (!msg && !test_mode_supports(c.test_mode, c.mode)) {
        // IC-Modus geändert, bisheriger Testmodus läuft dort nicht
        c.test_mode = TEST_SEQUENCE;
    }

    // Geschwindigkeit in Hz, z. B. 0.5, 2, 3.5 (Raster speed_hz_step)
    const cJSON *spd = cJSON_GetObjectItemCaseSensitive(body, "speed_hz");
    if (!msg && spd) {
        double x10 = cJSON_IsNumber(spd) ? spd->valuedouble * 10.0 : -1.0;
        uint32_t v = x10 > 0 && x10 < 1000 ? (uint32_t)(x10 + 0.5) : 0;
        if (x10 - v > 0.01 || v - x10 > 0.01 || !tester_speed_valid(v)) {
            msg = "Geschwindigkeit ungültig";
        } else {
            c.speed_x10 = (uint8_t)v;
        }
    }

    // Helligkeit in Prozent (ganzzahlig, Raster brightness_step)
    const cJSON *bri = cJSON_GetObjectItemCaseSensitive(body, "brightness");
    if (!msg && bri) {
        if (!cJSON_IsNumber(bri) || bri->valuedouble < 0 || bri->valuedouble > 100
            || bri->valuedouble != (int)bri->valuedouble
            || !tester_brightness_valid((uint32_t)bri->valueint)) {
            msg = "Helligkeit ungültig";
        } else {
            c.brightness = (uint8_t)bri->valueint;
        }
    }

    // Farbreihenfolge: "" = Standard des ICs. Ohne Angabe bleibt sie, außer
    // IC-Typ oder Modus haben sich geändert (dann gilt deren Standard).
    const cJSON *ord = cJSON_GetObjectItemCaseSensitive(body, "order");
    if (!msg && ord) {
        char o[8] = "";
        if (cJSON_IsString(ord) && strlen(ord->valuestring) < sizeof(o)) {
            for (size_t i = 0; ord->valuestring[i]; i++) {
                o[i] = (char)toupper((unsigned char)ord->valuestring[i]);
            }
        } else if (!cJSON_IsNull(ord)) {
            msg = "Farbreihenfolge ungültig";
        }
        if (!msg && o[0] && !tester_order_valid(o, c.mode)) {
            msg = "Farbreihenfolge passt nicht zum IC-Modus";
        }
        if (!msg) {
            // Standard nicht ausdrücklich speichern, damit "Standard" erkennbar bleibt
            if (strcmp(o, c.protocol->order[c.mode]) == 0) {
                o[0] = 0;
            }
            snprintf(c.order, sizeof(c.order), "%s", o);
        }
    } else if (!msg && (c.protocol != old_protocol || c.mode != old_mode)) {
        c.order[0] = 0;
    }
    cJSON_Delete(body);

    if (msg) {
        return send_error(req, "400 Bad Request", msg);
    }
    if (tester_set_config(&c) != ESP_OK) {
        return send_error(req, "400 Bad Request", "Konfiguration ungültig");
    }
    return send_json(req, config_json());
}

// ---------------------------------------------------------------------------
// Funktionen
// ---------------------------------------------------------------------------

static const char *func_id(tester_func_t f)
{
    switch (f) {
    case TESTER_FUNC_LOCATE: return "locate";
    case TESTER_FUNC_ORDER:  return "order";
    default:                 return "none";
    }
}

// Zustand aller Funktionen (Antwort auf GET und alle POSTs)
static cJSON *functions_json(void)
{
    tester_config_t c;
    tester_get_config(&c);
    tester_func_state_t st;
    tester_func_get(&st);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "active", func_id(st.func));
    cJSON_AddNumberToObject(r, "timeout_s", FUNC_TIMEOUT_S);

    cJSON *loc = cJSON_AddObjectToObject(r, "locate");
    cJSON_AddNumberToObject(loc, "pixel", st.func == TESTER_FUNC_LOCATE ? st.value : 0);
    cJSON_AddNumberToObject(loc, "max", PIXEL_MAX_COUNT);
    cJSON_AddNumberToObject(loc, "pixel_count", c.pixel_count);

    cJSON *ord = cJSON_AddObjectToObject(r, "order");
    cJSON_AddNumberToObject(ord, "channel", st.func == TESTER_FUNC_ORDER ? st.value : 0);
    cJSON_AddNumberToObject(ord, "channels", pixel_mode_channels(c.mode));
    cJSON_AddBoolToObject(ord, "available", c.mode != PIXEL_MODE_W);
    cJSON_AddNumberToObject(ord, "pixels", ORDER_PIXELS);
    cJSON_AddStringToObject(ord, "ic", c.protocol->name);
    cJSON_AddStringToObject(ord, "mode", pixel_mode_name(c.mode));
    cJSON_AddStringToObject(ord, "current", effective_order(&c));
    return r;
}

static esp_err_t api_functions_get(httpd_req_t *req)
{
    return send_json(req, functions_json());
}

// Liest {"<key>": n} mit ganzzahligem n in 0 … max
static bool read_index(httpd_req_t *req, const char *key, uint32_t max, uint32_t *out)
{
    cJSON *body = read_json(req);
    if (!body) {
        return false;
    }
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(body, key);
    bool ok = cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= max
              && v->valuedouble == (int)v->valuedouble;
    if (ok) {
        *out = (uint32_t)v->valueint;
    }
    cJSON_Delete(body);
    return ok;
}

// POST /api/functions/locate {"pixel": n}: n = 1 … max leuchtet, 0 = beenden
static esp_err_t api_locate_post(httpd_req_t *req)
{
    uint32_t n;
    if (!read_index(req, "pixel", PIXEL_MAX_COUNT, &n) || tester_locate(n) != ESP_OK) {
        return send_error(req, "400 Bad Request", "Pixelnummer ungültig");
    }
    return send_json(req, functions_json());
}

// POST /api/functions/order {"channel": k}: Kanal k (1 … 3/4) leuchtet, 0 = beenden
static esp_err_t api_order_post(httpd_req_t *req)
{
    uint32_t k;
    if (!read_index(req, "channel", 4, &k)) {
        return send_error(req, "400 Bad Request", "Kanal ungültig");
    }
    esp_err_t err = tester_order_channel(k);
    if (err == ESP_ERR_INVALID_STATE) {
        return send_error(req, "409 Conflict", "im IC-Modus W nicht verfügbar");
    }
    if (err != ESP_OK) {
        return send_error(req, "400 Bad Request", "Kanal ungültig");
    }
    return send_json(req, functions_json());
}

// POST /api/functions/stop: laufende Funktion beenden
static esp_err_t api_functions_stop(httpd_req_t *req)
{
    tester_func_stop();
    return send_json(req, functions_json());
}

// Captive-Portal-API nach RFC 8908 (Adresse wird per DHCP-Option 114 verteilt).
// Für Geräte am AP ist der Tester immer "captive": die Konfigurationsseite
// soll sich öffnen.
static esp_err_t api_captive(httpd_req_t *req)
{
#if CAPTIVE_DEBUG
    ESP_LOGI(TAG, "Captive-Portal-API abgefragt");
#endif
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "captive", wifi_mgr_ap_active());
    cJSON_AddStringToObject(r, "user-portal-url", "http://" WIFI_AP_IP_STR "/");
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    if (!s) {
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "application/captive+json");
    httpd_resp_set_hdr(req, "Cache-Control", "private");
    esp_err_t err = httpd_resp_sendstr(req, s);
    free(s);
    return err;
}

// ---------------------------------------------------------------------------
// Statische Dateien + Captive Portal
// ---------------------------------------------------------------------------

// true, wenn die Anfrage über den AP an einen fremden Host ging
// (z. B. connectivitycheck.gstatic.com) -> auf die Startseite umleiten.
static bool is_captive_request(httpd_req_t *req)
{
    if (!wifi_mgr_ap_active()) {
        return false;
    }
    char host[64];
    esp_err_t err = httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
    if (err == ESP_ERR_HTTPD_RESULT_TRUNC) {
        return true; // sehr langer Hostname: sicher nicht wir
    }
    if (err != ESP_OK) {
        return false;
    }
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = '\0';
    }
    if (strcmp(host, WIFI_AP_IP_STR) == 0) {
        return false;
    }
    wifi_status_t st;
    wifi_mgr_get_status(&st);
    char local[48];
    snprintf(local, sizeof(local), "%s.local", st.hostname);
    if (strcasecmp(host, local) == 0 || strcasecmp(host, st.hostname) == 0) {
        return false;
    }
    if (st.sta_connected && strcmp(host, st.sta_ip) == 0) {
        return false;
    }
    return true;
}

static const char *content_type(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) {
        return "text/plain";
    }
    if (!strcasecmp(ext, ".html")) return "text/html; charset=utf-8";
    if (!strcasecmp(ext, ".js"))   return "application/javascript; charset=utf-8";
    if (!strcasecmp(ext, ".css"))  return "text/css; charset=utf-8";
    if (!strcasecmp(ext, ".json")) return "application/json";
    if (!strcasecmp(ext, ".svg"))  return "image/svg+xml";
    if (!strcasecmp(ext, ".png"))  return "image/png";
    if (!strcasecmp(ext, ".ico"))  return "image/x-icon";
    return "text/plain";
}

static esp_err_t redirect_home(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" WIFI_AP_IP_STR "/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t static_get(httpd_req_t *req)
{
#if CAPTIVE_DEBUG
    {
        char host[64] = "";
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
        ESP_LOGI(TAG, "GET Host=%s URI=%s AP=%d", host, req->uri, wifi_mgr_ap_active());
    }
#endif
    if (is_captive_request(req)) {
#if CAPTIVE_DEBUG
        ESP_LOGI(TAG, "-> Umleitung auf Startseite");
#endif
        return redirect_home(req);
    }

    // Pfad ohne Query-String
    char uri[128];
    size_t n = strcspn(req->uri, "?#");
    if (n >= sizeof(uri) - 16) {
        return httpd_resp_send_err(req, HTTPD_414_URI_TOO_LONG, "URI zu lang");
    }
    memcpy(uri, req->uri, n);
    uri[n] = '\0';
    if (strstr(uri, "..")) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ungültiger Pfad");
    }
    if (uri[n - 1] == '/') {
        strlcat(uri, "index.html", sizeof(uri));
    }

    if (!s_fs_ok) {
        if (strcmp(uri, "/index.html") == 0) {
            httpd_resp_set_type(req, "text/html; charset=utf-8");
            return httpd_resp_send(req, FALLBACK_HTML, HTTPD_RESP_USE_STRLEN);
        }
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Nicht gefunden");
    }

    char path[sizeof(WEB_FS_BASE) + sizeof(uri)];
    snprintf(path, sizeof(path), "%s%s", WEB_FS_BASE, uri);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Nicht gefunden");
    }

    httpd_resp_set_type(req, content_type(path));
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    char *chunk = malloc(1024);
    if (!chunk) {
        fclose(f);
        return httpd_resp_send_500(req);
    }
    size_t r;
    esp_err_t err = ESP_OK;
    while ((r = fread(chunk, 1, 1024, f)) > 0) {
        err = httpd_resp_send_chunk(req, chunk, r);
        if (err != ESP_OK) {
            break;
        }
    }
    free(chunk);
    fclose(f);
    if (err != ESP_OK) {
        return err;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------

static void mount_fs(void)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path              = WEB_FS_BASE,
        .partition_label        = WEB_FS_LABEL,
        .format_if_mount_failed = false,
        .dont_mount             = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Dateisystem nicht verfügbar (%s) – 'pio run -t uploadfs' ausführen",
                 esp_err_to_name(err));
        s_fs_ok = false;
        return;
    }
    size_t total = 0, used = 0;
    esp_littlefs_info(WEB_FS_LABEL, &total, &used);
    ESP_LOGI(TAG, "Dateisystem: %u von %u kB belegt", (unsigned)(used / 1024), (unsigned)(total / 1024));
    s_fs_ok = true;
}

esp_err_t web_server_start(void)
{
    ESP_LOGI(TAG, "Letzter Neustart: %s", reset_reason_text());
    mount_fs();

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.uri_match_fn     = httpd_uri_match_wildcard;
    cfg.max_uri_handlers = 20;
    cfg.lru_purge_enable = true;
    cfg.stack_size       = 8192;

    httpd_handle_t server = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "HTTP-Server");

    const httpd_uri_t uris[] = {
        { .uri = "/api/info",         .method = HTTP_GET,  .handler = api_info },
        { .uri = "/api/wifi/status",  .method = HTTP_GET,  .handler = api_wifi_status },
        { .uri = "/api/wifi/scan",    .method = HTTP_GET,  .handler = api_wifi_scan },
        { .uri = "/api/wifi/connect", .method = HTTP_POST, .handler = api_wifi_connect },
        { .uri = "/api/wifi/ap_off",  .method = HTTP_POST, .handler = api_wifi_ap_off },
        { .uri = "/api/wifi/forget",  .method = HTTP_POST, .handler = api_wifi_forget },
        { .uri = "/api/captive",      .method = HTTP_GET,  .handler = api_captive },
        { .uri = "/api/config",       .method = HTTP_GET,  .handler = api_config_get },
        { .uri = "/api/config",       .method = HTTP_POST, .handler = api_config_post },
        { .uri = "/api/functions",        .method = HTTP_GET,  .handler = api_functions_get },
        { .uri = "/api/functions/locate", .method = HTTP_POST, .handler = api_locate_post },
        { .uri = "/api/functions/order",  .method = HTTP_POST, .handler = api_order_post },
        { .uri = "/api/functions/stop",   .method = HTTP_POST, .handler = api_functions_stop },
        { .uri = "/*",                .method = HTTP_GET,  .handler = static_get }, // zuletzt!
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &uris[i]), TAG, "URI %s", uris[i].uri);
    }
    ESP_LOGI(TAG, "Webserver auf Port %d gestartet", cfg.server_port);
    return ESP_OK;
}
