idf_component_register(
    SRCS "nav.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lvgl__lvgl
        extra_screens
        refuel_panel
)
