#include "wifi_mgr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"

#include "config.h"
#include "settings.h"

static const char *TAG = "wifi";

// ---------------------------------------------------------------------------
// Ereignisse an den WLAN-Task (alle Zustandsänderungen laufen dort)
// ---------------------------------------------------------------------------

typedef enum {
    EV_GOT_IP,
    EV_DISCONNECTED,
    EV_CMD_CONNECT,
    EV_CMD_AP_OFF,
    EV_CMD_FORGET,
} ev_type_t;

typedef struct {
    ev_type_t type;
    int       reason;
    uint32_t  ip;
    char      ssid[33];
    char      pass[65];
} ev_t;

static QueueHandle_t     s_queue;
static SemaphoreHandle_t s_lock;
static wifi_status_t     s_status;   // geschützt durch s_lock

static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static char         s_hostname[32];
static char         s_device_name[33];

// Zustand, nur im WLAN-Task verwendet
static bool    s_has_creds;
static char    s_ssid[33];
static char    s_pass[65];
static bool    s_connected;
static uint32_t s_sta_ip;
static bool    s_ap_on;
static bool    s_boot_phase;
static int64_t s_down_since;
static int64_t s_next_try;
static int64_t s_ap_off_at;

static bool              s_testing;
static int64_t           s_test_deadline;
static char              s_test_ssid[33];
static char              s_test_pass[65];
static wifi_test_state_t s_test_state;
static char              s_test_error[64];

static int64_t now_s(void)
{
    return esp_timer_get_time() / 1000000;
}

// ---------------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------------

static void apply_ap_config(void)
{
    wifi_config_t c = { 0 };
    strlcpy((char *)c.ap.ssid, s_device_name, sizeof(c.ap.ssid));
    c.ap.ssid_len       = strlen(s_device_name);
    c.ap.channel        = WIFI_AP_CHANNEL;
    c.ap.authmode       = WIFI_AUTH_OPEN;
    c.ap.max_connection = WIFI_AP_MAX_CLIENTS;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &c));
}

static void apply_sta_config(const char *ssid, const char *pass)
{
    wifi_config_t c = { 0 };
    strlcpy((char *)c.sta.ssid, ssid, sizeof(c.sta.ssid));
    strlcpy((char *)c.sta.password, pass, sizeof(c.sta.password));
    c.sta.threshold.authmode = WIFI_AUTH_OPEN;   // jedes Netz akzeptieren
    c.sta.sae_pwe_h2e        = WPA3_SAE_PWE_BOTH; // WPA3 ebenfalls
    c.sta.pmf_cfg.capable    = true;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &c));
}

// AP ein-/ausschalten. Der Client-Teil bleibt immer aktiv (APSTA bzw. STA).
static void set_ap(bool on)
{
    if (on == s_ap_on) {
        return;
    }
    if (on) {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        apply_ap_config();
        ESP_LOGI(TAG, "Access Point AN: %s, http://%s/", s_device_name, WIFI_AP_IP_STR);
    } else {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_LOGI(TAG, "Access Point AUS");
    }
    s_ap_on = on;
}

static int ap_client_count(void)
{
    if (!s_ap_on) {
        return 0;
    }
    wifi_sta_list_t list;
    if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) {
        return 0;
    }
    return list.num;
}

static bool is_fatal_reason(int r)
{
    switch (r) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_NO_AP_FOUND:
    case 210: // NO_AP_FOUND_W_COMPATIBLE_SECURITY
    case 211: // NO_AP_FOUND_IN_AUTHMODE_THRESHOLD
    case 212: // NO_AP_FOUND_IN_RSSI_THRESHOLD
        return true;
    default:
        return false;
    }
}

static void reason_text(int r, char *buf, size_t len)
{
    switch (r) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        snprintf(buf, len, "Anmeldung fehlgeschlagen – Passwort falsch?");
        break;
    case WIFI_REASON_NO_AP_FOUND:
    case 210:
    case 211:
    case 212:
        snprintf(buf, len, "Netz nicht gefunden");
        break;
    default:
        snprintf(buf, len, "Verbindung fehlgeschlagen (Code %d)", r);
        break;
    }
}

static void test_fail(const char *msg)
{
    ESP_LOGW(TAG, "Test '%s' fehlgeschlagen: %s", s_test_ssid, msg);
    s_testing    = false;
    s_test_state = WIFI_TEST_FAILED;
    strlcpy(s_test_error, msg, sizeof(s_test_error));
    esp_wifi_disconnect();

    if (s_has_creds) {
        // Zurück zu den bisherigen Zugangsdaten
        apply_sta_config(s_ssid, s_pass);
        s_down_since = now_s();
        s_next_try   = s_down_since;
    }
}

static void ip_to_str(uint32_t ip, char *buf, size_t len)
{
    esp_ip4_addr_t a = { .addr = ip };
    snprintf(buf, len, IPSTR, IP2STR(&a));
}

static void update_status(void)
{
    wifi_status_t st = { 0 };
    int64_t now = now_s();

    st.ap_active  = s_ap_on;
    strlcpy(st.ap_ssid, s_device_name, sizeof(st.ap_ssid));
    strlcpy(st.ap_ip, WIFI_AP_IP_STR, sizeof(st.ap_ip));
    st.ap_clients  = ap_client_count();
    st.ap_off_in_s = (s_ap_on && s_ap_off_at) ? (int)(s_ap_off_at > now ? s_ap_off_at - now : 0) : -1;

    st.sta_configured = s_has_creds;
    if (s_has_creds) {
        strlcpy(st.sta_ssid, s_ssid, sizeof(st.sta_ssid));
    }
    st.sta_connected = s_connected;
    if (s_connected) {
        ip_to_str(s_sta_ip, st.sta_ip, sizeof(st.sta_ip));
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            st.sta_rssi = ap.rssi;
        }
    }

    st.test_state = s_test_state;
    strlcpy(st.test_ssid, s_test_ssid, sizeof(st.test_ssid));
    strlcpy(st.test_error, s_test_error, sizeof(st.test_error));
    strlcpy(st.hostname, s_hostname, sizeof(st.hostname));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status = st;
    xSemaphoreGive(s_lock);
}

// ---------------------------------------------------------------------------
// WLAN-Task
// ---------------------------------------------------------------------------

static void handle_event(const ev_t *ev)
{
    int64_t now = now_s();

    switch (ev->type) {
    case EV_GOT_IP: {
        s_connected  = true;
        s_sta_ip     = ev->ip;
        s_boot_phase = false;
        char ip[16];
        ip_to_str(ev->ip, ip, sizeof(ip));

        if (s_testing) {
            s_testing = false;
            strlcpy(s_ssid, s_test_ssid, sizeof(s_ssid));
            strlcpy(s_pass, s_test_pass, sizeof(s_pass));
            s_has_creds = true;
            if (settings_set_wifi(s_ssid, s_pass) != ESP_OK) {
                ESP_LOGE(TAG, "Zugangsdaten konnten nicht gespeichert werden");
            }
            s_test_state = WIFI_TEST_OK;
            s_test_error[0] = '\0';
            if (s_ap_on) {
                s_ap_off_at = now + WIFI_AP_OFF_DELAY_S;
            }
            ESP_LOGI(TAG, "Neues WLAN '%s' gespeichert, IP %s", s_ssid, ip);
        } else if (s_ap_on) {
            // Verbindung wieder da: AP aus, außer jemand ist gerade verbunden
            if (ap_client_count() > 0) {
                s_ap_off_at = now + WIFI_AP_OFF_DELAY_S;
            } else {
                set_ap(false);
            }
        }
        ESP_LOGI(TAG, "Verbunden mit '%s', IP %s, http://%s.local/",
                 s_ssid, ip, s_hostname);
        break;
    }

    case EV_DISCONNECTED: {
        bool was_connected = s_connected;
        s_connected = false;
        s_sta_ip    = 0;
        if (s_testing) {
            if (ev->reason == WIFI_REASON_ASSOC_LEAVE) {
                break; // eigenes Trennen vom alten Netz
            }
            if (is_fatal_reason(ev->reason)) {
                char msg[64];
                reason_text(ev->reason, msg, sizeof(msg));
                test_fail(msg);
            } else {
                esp_wifi_connect(); // bis zum Timeout weiter versuchen
            }
        } else if (was_connected) {
            ESP_LOGW(TAG, "Verbindung zu '%s' verloren (Grund %d)", s_ssid, ev->reason);
            s_down_since = now;
            s_next_try   = now + 1;
            s_ap_off_at  = 0;
        }
        break;
    }

    case EV_CMD_CONNECT:
        ESP_LOGI(TAG, "Teste neue Zugangsdaten für '%s'", ev->ssid);
        strlcpy(s_test_ssid, ev->ssid, sizeof(s_test_ssid));
        strlcpy(s_test_pass, ev->pass, sizeof(s_test_pass));
        s_testing       = true;
        s_test_state    = WIFI_TEST_CONNECTING;
        s_test_error[0] = '\0';
        s_test_deadline = now + WIFI_TEST_TIMEOUT_S;
        s_ap_off_at     = 0;
        esp_wifi_disconnect();
        s_connected = false;
        apply_sta_config(s_test_ssid, s_test_pass);
        esp_wifi_connect();
        break;

    case EV_CMD_AP_OFF:
        if (s_connected) {
            s_ap_off_at = 0;
            set_ap(false);
        }
        break;

    case EV_CMD_FORGET:
        ESP_LOGW(TAG, "WLAN-Zugangsdaten werden gelöscht");
        settings_erase_wifi();
        s_has_creds     = false;
        s_ssid[0]       = '\0';
        s_pass[0]       = '\0';
        s_testing       = false;
        s_test_state    = WIFI_TEST_IDLE;
        s_test_error[0] = '\0';
        s_ap_off_at     = 0;
        esp_wifi_disconnect();
        s_connected = false;
        set_ap(true);
        break;
    }
}

static void tick(void)
{
    int64_t now = now_s();

    if (s_testing) {
        if (now >= s_test_deadline) {
            test_fail("Zeitüberschreitung – keine IP-Adresse erhalten");
        }
    } else if (s_has_creds && !s_connected) {
        if (!s_ap_on) {
            int timeout = s_boot_phase ? WIFI_BOOT_TIMEOUT_S : WIFI_LOST_TIMEOUT_S;
            if (now - s_down_since >= timeout) {
                ESP_LOGW(TAG, "Keine Verbindung zu '%s' – Access Point wird aktiviert", s_ssid);
                s_boot_phase = false;
                set_ap(true);
                s_next_try = now + WIFI_RETRY_INTERVAL_S;
            } else if (now >= s_next_try) {
                esp_wifi_connect();
                s_next_try = now + 5;
            }
        } else if (now >= s_next_try) {
            // Verbindungsversuche stören den AP kurz -> nur, wenn niemand verbunden ist
            if (ap_client_count() == 0) {
                ESP_LOGI(TAG, "Neuer Verbindungsversuch zu '%s'", s_ssid);
                esp_wifi_connect();
            }
            s_next_try = now + WIFI_RETRY_INTERVAL_S;
        }
    }

    if (s_ap_off_at && now >= s_ap_off_at) {
        s_ap_off_at = 0;
        if (s_connected) {
            set_ap(false);
        }
    }
}

static void wifi_task(void *arg)
{
    ev_t ev;
    while (1) {
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(1000)) == pdTRUE) {
            handle_event(&ev);
        }
        tick();
        update_status();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ev_t ev = { 0 };
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(s_ap_netif, &ip) == ESP_OK) {
            ESP_LOGI(TAG, "AP gestartet, Adresse " IPSTR, IP2STR(&ip.ip));
        }
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ev.type   = EV_DISCONNECTED;
        ev.reason = ((wifi_event_sta_disconnected_t *)data)->reason;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ev.type = EV_GOT_IP;
        ev.ip   = ((ip_event_got_ip_t *)data)->ip_info.ip.addr;
    } else {
        return;
    }
    xQueueSend(s_queue, &ev, 0);
}

// ---------------------------------------------------------------------------
// mDNS
// ---------------------------------------------------------------------------

static void start_mdns(void)
{
    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mDNS-Start fehlgeschlagen: %s", esp_err_to_name(err));
        return;
    }
    mdns_hostname_set(s_hostname);
    mdns_instance_name_set(s_device_name);

    mdns_txt_item_t txt[] = {
        { "version", FW_VERSION },
        { "name",    s_device_name },
        { "api",     "/api" },
    };
    mdns_service_add(s_device_name, "_pixeltester", "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
    mdns_service_add(s_device_name, "_http", "_tcp", 80, NULL, 0);
    ESP_LOGI(TAG, "mDNS: %s.local, Dienst _pixeltester._tcp", s_hostname);
}

// ---------------------------------------------------------------------------
// Öffentliche API
// ---------------------------------------------------------------------------

esp_err_t wifi_mgr_start(void)
{
    s_queue = xQueueCreate(8, sizeof(ev_t));
    s_lock  = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_queue && s_lock, ESP_ERR_NO_MEM, TAG, "kein Speicher");

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Event-Loop");
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif  = esp_netif_create_default_wifi_ap();

    // AP-Adresse setzen (siehe config.h) und Captive-Portal-API per DHCP
    // mitteilen (Option 114, RFC 8910/8908). Muss vor esp_wifi_start() passieren,
    // sonst startet der DHCP-Server mit der Standardadresse 192.168.4.1.
    static char capport_uri[] = "http://" WIFI_AP_IP_STR "/api/captive";
    esp_netif_ip_info_t ip = { 0 };
    esp_netif_str_to_ip4(WIFI_AP_IP_STR, &ip.ip);
    esp_netif_str_to_ip4(WIFI_AP_IP_STR, &ip.gw);
    esp_netif_str_to_ip4(WIFI_AP_NETMASK_STR, &ip.netmask);
    esp_netif_dhcps_stop(s_ap_netif);
    ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(s_ap_netif, &ip), TAG, "AP-Adresse");
    esp_err_t err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                                           capport_uri, strlen(capport_uri));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "DHCP-Option 114 nicht gesetzt: %s", esp_err_to_name(err));
    }
    esp_netif_dhcps_start(s_ap_netif);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "WLAN-Init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Storage");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "Events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "Events");

    // Namen aus der MAC-Adresse
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_hostname, sizeof(s_hostname), WIFI_HOSTNAME_PREFIX "%02x%02x", mac[4], mac[5]);
    snprintf(s_device_name, sizeof(s_device_name), WIFI_AP_SSID_PREFIX "%02X%02X", mac[4], mac[5]);
    esp_netif_set_hostname(s_sta_netif, s_hostname);

    s_has_creds = settings_get_wifi(s_ssid, sizeof(s_ssid), s_pass, sizeof(s_pass)) == ESP_OK
                  && s_ssid[0] != '\0';

    if (s_has_creds) {
        ESP_LOGI(TAG, "Gespeichertes WLAN '%s' – verbinde …", s_ssid);
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Modus");
        apply_sta_config(s_ssid, s_pass);
        s_ap_on      = false;
        s_boot_phase = true;
        s_down_since = now_s();
        s_next_try   = s_down_since; // erster Versuch im Task
    } else {
        ESP_LOGI(TAG, "Kein WLAN gespeichert");
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "Modus");
        apply_ap_config();
        s_ap_on = true;
        ESP_LOGI(TAG, "Access Point AN: %s, http://%s/", s_device_name, WIFI_AP_IP_STR);
    }
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "WLAN-Start");

    start_mdns();
    update_status();

    BaseType_t ok = xTaskCreate(wifi_task, "wifi_mgr", 4096, NULL, 5, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "Task");
    return ESP_OK;
}

void wifi_mgr_get_status(wifi_status_t *st)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *st = s_status;
    xSemaphoreGive(s_lock);
}

const char *wifi_mgr_hostname(void)
{
    return s_hostname;
}

const char *wifi_mgr_device_name(void)
{
    return s_device_name;
}

bool wifi_mgr_ap_active(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool on = s_status.ap_active;
    xSemaphoreGive(s_lock);
    return on;
}

esp_err_t wifi_mgr_scan(wifi_scan_entry_t *out, size_t max, size_t *count)
{
    *count = 0;
    wifi_status_t st;
    wifi_mgr_get_status(&st);
    if (st.test_state == WIFI_TEST_CONNECTING) {
        return ESP_ERR_INVALID_STATE;
    }

    wifi_scan_config_t sc = { .show_hidden = false };
    ESP_RETURN_ON_ERROR(esp_wifi_scan_start(&sc, true), TAG, "Scan");

    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num == 0) {
        return ESP_OK;
    }
    wifi_ap_record_t *recs = calloc(num, sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return ESP_ERR_NO_MEM;
    }
    esp_wifi_scan_get_ap_records(&num, recs);

    for (uint16_t i = 0; i < num; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') {
            continue;
        }
        // Gleiche SSID (mehrere Access Points) nur einmal, mit bestem Signal
        size_t j;
        for (j = 0; j < *count; j++) {
            if (strcmp(out[j].ssid, ssid) == 0) {
                if (recs[i].rssi > out[j].rssi) {
                    out[j].rssi = recs[i].rssi;
                }
                break;
            }
        }
        if (j == *count && *count < max) {
            strlcpy(out[j].ssid, ssid, sizeof(out[j].ssid));
            out[j].rssi   = recs[i].rssi;
            out[j].secure = recs[i].authmode != WIFI_AUTH_OPEN;
            (*count)++;
        }
    }
    free(recs);

    // Nach Signalstärke sortieren
    for (size_t a = 1; a < *count; a++) {
        wifi_scan_entry_t e = out[a];
        size_t b = a;
        while (b > 0 && out[b - 1].rssi < e.rssi) {
            out[b] = out[b - 1];
            b--;
        }
        out[b] = e;
    }
    return ESP_OK;
}

esp_err_t wifi_mgr_connect(const char *ssid, const char *password)
{
    if (!password) {
        password = "";
    }
    size_t sl = ssid ? strlen(ssid) : 0;
    size_t pl = strlen(password);
    ESP_RETURN_ON_FALSE(sl >= 1 && sl <= 32, ESP_ERR_INVALID_ARG, TAG, "SSID-Länge");
    ESP_RETURN_ON_FALSE(pl == 0 || (pl >= 8 && pl <= 64), ESP_ERR_INVALID_ARG, TAG, "Passwort-Länge");

    ev_t ev = { .type = EV_CMD_CONNECT };
    strlcpy(ev.ssid, ssid, sizeof(ev.ssid));
    strlcpy(ev.pass, password, sizeof(ev.pass));
    // Status sofort auf "verbinde", damit die Webseite nicht den alten Stand sieht
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.test_state = WIFI_TEST_CONNECTING;
    strlcpy(s_status.test_ssid, ssid, sizeof(s_status.test_ssid));
    s_status.test_error[0] = '\0';
    xSemaphoreGive(s_lock);
    return xQueueSend(s_queue, &ev, pdMS_TO_TICKS(100)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_mgr_ap_off(void)
{
    wifi_status_t st;
    wifi_mgr_get_status(&st);
    ESP_RETURN_ON_FALSE(st.sta_connected, ESP_ERR_INVALID_STATE, TAG, "nicht als Client verbunden");
    ev_t ev = { .type = EV_CMD_AP_OFF };
    return xQueueSend(s_queue, &ev, pdMS_TO_TICKS(100)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_mgr_forget(void)
{
    ev_t ev = { .type = EV_CMD_FORGET };
    return xQueueSend(s_queue, &ev, pdMS_TO_TICKS(100)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
