idf_component_register(
    SRCS "sound.c"
    INCLUDE_DIRS "include"
    REQUIRES
        bsp_extra
        fatfs
        espressif__esp_codec_dev
        espressif__esp_lcd_touch
        espressif__esp32_p4_function_ev_board
)
