#pragma once

// Dauerhafte Einstellungen im NVS (überstehen Neustart und Flashen der App).

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t settings_init(void);

// Allgemein: Zeichenketten. ESP_ERR_NVS_NOT_FOUND, wenn nicht gespeichert.
esp_err_t settings_get_str(const char *key, char *buf, size_t len);
esp_err_t settings_set_str(const char *key, const char *value);
esp_err_t settings_erase(const char *key);

// Allgemein: Zahlen
esp_err_t settings_get_u32(const char *key, uint32_t *value);
esp_err_t settings_set_u32(const char *key, uint32_t value);

// Name des zuletzt gewählten Protokolls
esp_err_t settings_get_protocol(char *name, size_t len);
esp_err_t settings_set_protocol(const char *name);

// WLAN-Zugangsdaten (Client)
esp_err_t settings_get_wifi(char *ssid, size_t ssid_len, char *pass, size_t pass_len);
esp_err_t settings_set_wifi(const char *ssid, const char *pass);
esp_err_t settings_erase_wifi(void);

#ifdef __cplusplus
}
#endif
