idf_component_register(
    SRCS "splash.c"
    INCLUDE_DIRS "include"
    REQUIRES
        gui
        esp32_p4_function_ev_board
        lvgl__lvgl
        heap
)
