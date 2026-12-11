idf_component_register(
    SRCS "ftp_server.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lwip
        freertos
        fatfs
        vfs
)
