idf_component_register(
    SRCS "backlight.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_adc
        esp_timer
        lvgl__lvgl
        drive_state
        espressif__esp32_p4_function_ev_board
)
