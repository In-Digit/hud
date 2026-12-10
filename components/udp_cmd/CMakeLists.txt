idf_component_register(
    SRCS "udp_cmd.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lwip
        freertos
)
