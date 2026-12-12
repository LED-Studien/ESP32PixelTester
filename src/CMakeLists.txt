idf_component_register(
    SRCS
        "main.c"
        "tester.c"
        "status_led.c"
        "button.c"
        "settings.c"
        "pixel_protocol.c"
        "pixel_strip.c"
        "pixel_backend_rmt.c"
        "wifi_mgr.c"
        "dns_server.c"
        "web_server.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_driver_rmt esp_driver_gpio esp_timer nvs_flash
        esp_wifi esp_netif esp_event esp_http_server json lwip
)
