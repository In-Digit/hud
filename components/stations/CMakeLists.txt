idf_component_register(
    SRCS "stations.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        freertos
)
