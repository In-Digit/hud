idf_component_register(
    SRCS "extra_screens.c" "logs_screen.c" "settings_screen.c" "trip_screen.c" "media_curtain.c"
    INCLUDE_DIRS "include"
    REQUIRES
        gui
        lvgl__lvgl
        wifi_manager
        data_source
        logger
        hud_proto
        heap
        sound
        tires
        udp_cmd
        refuel_flow
        trip
        ota_update
        ui_common
)
