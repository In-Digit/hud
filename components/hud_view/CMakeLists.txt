idf_component_register(
    SRCS "hud_view.c"
    INCLUDE_DIRS "include"
    REQUIRES
        hud_proto
        gui
        lvgl__lvgl
)
