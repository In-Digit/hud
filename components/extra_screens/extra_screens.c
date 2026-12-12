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

lv_obj_t *create_settings_screen(void)
{
    return make_placeholder_screen("НАСТРОЙКИ");
}

lv_obj_t *create_debug_screen(void)
{
    return make_placeholder_screen("ОТЛАДКА");
}

/* Шторка на верхнем слое: полноэкранная, приборка остаётся под ней
 * (LVGL не перерисовывает невидимое — лишней работы нет). */
static lv_obj_t *s_trip_curtain = NULL;

/* Закрытие по кнопке: уезжает вниз с анимацией, потом прячется. */
static void trip_curtain_hide_anim_cb(lv_anim_t *a)
{
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj != NULL) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_trip_close(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_trip_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    /* Шторка приезжает СВЕРХУ (свайп вниз) — значит и уезжает вверх.
     * Движение следует за пальцем, как у шторки заправки. */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_trip_curtain);
    lv_anim_set_values(&a, 0, -h);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_set_ready_cb(&a, trip_curtain_hide_anim_cb);
    lv_anim_start(&a);

    ESP_LOGI(TAG, "шторка ДЕТАЛИ ПОЕЗДКИ уезжает вверх");
}

/* Показ: выезжает сверху вниз, как палец при свайпе. */
void trip_details_curtain_show(void)
{
    if (s_trip_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    lv_obj_set_pos(s_trip_curtain, 0, -h);
    lv_obj_remove_flag(s_trip_curtain, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_trip_curtain);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_trip_curtain);
    lv_anim_set_values(&a, -h, 0);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    ESP_LOGI(TAG, "шторка ДЕТАЛИ ПОЕЗДКИ приезжает сверху");
}

lv_obj_t *create_trip_details_curtain(void)
{
    lv_obj_t *obj = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);

    lv_display_t *disp = lv_display_get_default();
    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (w <= 0) w = 1024;
    if (h <= 0) h = 600;

    lv_obj_set_size(obj, w, h);
    lv_obj_set_pos(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(BG_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(obj);
    lv_label_set_text(lbl, "ДЕТАЛИ ПОЕЗДКИ");
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(TITLE_COLOR), LV_PART_MAIN);
    lv_obj_center(lbl);

    /* Кнопка закрытия: свайп для закрытия не используем (в машине легко
     * махнуть случайно), как и у шторки заправки. */
    lv_obj_t *btn = lv_obj_create(obj);
    lv_obj_remove_style_all(btn);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, 300, 70);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -60);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x442222), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn, on_trip_close, LV_EVENT_CLICKED, NULL);

    lv_obj_t *btn_lbl = lv_label_create(btn);
    lv_label_set_text(btn_lbl, "ЗАКРЫТЬ");
    lv_obj_set_style_text_font(btn_lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(btn_lbl, lv_color_hex(0xFF8888), LV_PART_MAIN);
    lv_obj_center(btn_lbl);

    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    s_trip_curtain = obj;
    ESP_LOGI(TAG, "создана шторка: ДЕТАЛИ ПОЕЗДКИ");
    return obj;
}
