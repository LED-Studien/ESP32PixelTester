#include "settings.h"

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "settings";

#define NVS_NAMESPACE  "pixeltester"
#define KEY_PROTOCOL   "protocol"
#define KEY_WIFI_SSID  "wifi_ssid"
#define KEY_WIFI_PASS  "wifi_pass"

esp_err_t settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS wird neu formatiert");
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS löschen");
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t settings_get_str(const char *key, char *buf, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_str(h, key, buf, &len);
    nvs_close(h);
    return err;
}

esp_err_t settings_set_str(const char *key, const char *value)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h), TAG, "NVS öffnen");
    esp_err_t err = nvs_set_str(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t settings_erase(const char *key)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h), TAG, "NVS öffnen");
    esp_err_t err = nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t settings_get_u32(const char *key, uint32_t *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_u32(h, key, value);
    nvs_close(h);
    return err;
}

esp_err_t settings_set_u32(const char *key, uint32_t value)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h), TAG, "NVS öffnen");
    esp_err_t err = nvs_set_u32(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t settings_get_protocol(char *name, size_t len)
{
    return settings_get_str(KEY_PROTOCOL, name, len);
}

esp_err_t settings_set_protocol(const char *name)
{
    return settings_set_str(KEY_PROTOCOL, name);
}

esp_err_t settings_get_wifi(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    esp_err_t err = settings_get_str(KEY_WIFI_SSID, ssid, ssid_len);
    if (err != ESP_OK) {
        return err;
    }
    err = settings_get_str(KEY_WIFI_PASS, pass, pass_len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        pass[0] = '\0'; // offenes Netz
        err = ESP_OK;
    }
    return err;
}

esp_err_t settings_set_wifi(const char *ssid, const char *pass)
{
    ESP_RETURN_ON_ERROR(settings_set_str(KEY_WIFI_SSID, ssid), TAG, "SSID speichern");
    return settings_set_str(KEY_WIFI_PASS, pass ? pass : "");
}

esp_err_t settings_erase_wifi(void)
{
    ESP_RETURN_ON_ERROR(settings_erase(KEY_WIFI_SSID), TAG, "SSID löschen");
    return settings_erase(KEY_WIFI_PASS);
}
