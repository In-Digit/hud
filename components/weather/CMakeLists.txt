idf_component_register(
    SRCS "weather.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_client
        esp-tls
        mbedtls
        json
        nvs_flash
        esp_timer
)
