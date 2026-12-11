idf_component_register(
    SRCS "refuel_flow.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        freertos
        udp_cmd
)
