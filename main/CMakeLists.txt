idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        wifi_manager
        hud_proto
        gui
        hud_view
        rtc_driver
        ntp_sync
        logger
        hud_state
        ui_config
        fuel_anchor
        refuel_panel
        sound
        data_source
        lvgl__lvgl
        espressif__esp_lvgl_port
        espressif__esp32_p4_function_ev_board
        espressif__esp_lcd_touch
        bsp_extra
)
