idf_component_register(
    SRCS "extra_screens.c" "logs_screen.c"
    INCLUDE_DIRS "include"
    REQUIRES
        gui
        lvgl__lvgl
        wifi_manager
        data_source
        logger
        hud_proto
        heap
)
