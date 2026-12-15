idf_component_register(
    SRCS "ota_update.c"
    INCLUDE_DIRS "include"
    REQUIRES
        app_update
        logger
        esp_app_format
        data_source
        triplog
        sound
        trip
)
