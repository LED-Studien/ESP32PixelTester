#include "button.h"

#include <stdatomic.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "button";

#define POLL_MS 20

static int         s_gpio;
static uint32_t    s_long_ms;
static uint32_t    s_very_long_ms;
static button_cb_t s_very_long_cb;
static atomic_bool s_long_pending;

static void button_task(void *arg)
{
    uint32_t pressed_ms = 0;
    bool very_long_fired = false;

    while (1) {
        bool pressed = gpio_get_level(s_gpio) == 0; // aktiv Low
        if (pressed) {
            pressed_ms += POLL_MS;
            if (pressed_ms == s_long_ms) {
                ESP_LOGI(TAG, "Loslassen: Protokoll wechseln – weiter halten (%lu s): WLAN zurücksetzen",
                         (unsigned long)(s_very_long_ms / 1000));
            }
            if (!very_long_fired && pressed_ms >= s_very_long_ms) {
                very_long_fired = true;
                ESP_LOGW(TAG, "sehr langer Druck erkannt");
                if (s_very_long_cb) {
                    s_very_long_cb();
                }
            }
        } else {
            if (pressed_ms >= s_long_ms && !very_long_fired) {
                atomic_store(&s_long_pending, true);
                ESP_LOGI(TAG, "langer Druck erkannt");
            }
            pressed_ms = 0;
            very_long_fired = false;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

esp_err_t button_init(int gpio, uint32_t long_ms, uint32_t very_long_ms,
                      button_cb_t very_long_cb)
{
    s_gpio         = gpio;
    s_long_ms      = long_ms;
    s_very_long_ms = very_long_ms;
    s_very_long_cb = very_long_cb;

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << gpio,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "GPIO");

    BaseType_t ok = xTaskCreate(button_task, "button", 3072, NULL, 5, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "Task");
    return ESP_OK;
}

bool button_long_press_pending(void)
{
    return atomic_load(&s_long_pending);
}

bool button_take_long_press(void)
{
    return atomic_exchange(&s_long_pending, false);
}
