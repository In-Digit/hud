idf_component_register(
    SRCS "rtc_driver.c"
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        espressif__esp32_p4_function_ev_board
)
