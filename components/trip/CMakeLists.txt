idf_component_register(
    SRCS "trip.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        freertos
        esp_timer
)
