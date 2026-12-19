idf_component_register(
    SRCS "refuel_panel.c"
    INCLUDE_DIRS "include"
    REQUIRES
        gui
        lvgl__lvgl
        esp_http_client
        udp_cmd
        stations
        refuel_flow
        ui_common
)
