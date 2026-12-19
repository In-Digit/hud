set(SRCS
    "screens/ui_mainScreen.c"

    "images/ui_img_speed_png.c"
    "images/ui_img_iconwifi_png.c"
    "images/ui_img_serverwifi_png.c"
    "images/ui_img_gps_png.c"
    "images/ui_img_esp_png.c"
    "images/ui_img_green_cat_png.c"
    "images/ui_img_yellow_cat_png.c"
    "images/ui_img_cyan_cat_png.c"
    "images/ui_img_red_cat_png.c"

    "fonts/ui_font_BaseFont.c"
    "fonts/ui_font_BaseFont16.c"
    "fonts/ui_font_BaseFont20.c"
    "fonts/ui_font_Digital.c"
    "fonts/ui_font_SSaverFont.c"
)

idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS "include" "screens"
    REQUIRES lvgl__lvgl
        ui_common
)
