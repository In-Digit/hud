idf_component_register(
    SRCS "triplog.c"
    INCLUDE_DIRS "include"
    REQUIRES
        fatfs
        esp_timer
        nvs_flash
)
