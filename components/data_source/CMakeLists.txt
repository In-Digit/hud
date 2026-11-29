idf_component_register(
    SRCS "data_source.c"
    INCLUDE_DIRS "include"
    REQUIRES
        hud_proto
        lwip
        esp_timer
)
