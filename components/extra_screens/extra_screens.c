/*
 * extra_screens — экраны и шторки-заглушки. См. extra_screens.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extra_screens.h"

#include "esp_log.h"
#include "gui_assets.h"

static const char *TAG = "EXTRA";

#define BG_COLOR   0x101820
#define TITLE_COLOR 0x00FF66

/* Общая болванка экрана: тёмный фон + название по центру. */
static lv_obj_t *make_placeholder_screen(const char *title)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(scr);
    lv_label_set_text(lbl, title);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(TITLE_COLOR), LV_PART_MAIN);
    lv_obj_center(lbl);

    ESP_LOGI(TAG, "создан экран: %s", title);
    return scr;
}

lv_obj_t *create_debug_screen(void)
{
    return make_placeholder_screen("ОТЛАДКА");
}

