idf_component_register(
    SRCS "hud_view.c"
    INCLUDE_DIRS "include"
    REQUIRES
        hud_proto
        hud_state
        gui
        lvgl__lvgl
)
