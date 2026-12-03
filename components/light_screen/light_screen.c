/*
 * light_screen — реализация. См. light_screen.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "light_screen.h"

#include <stdio.h>

#include "esp_log.h"
#include "gui_assets.h"

static const char *TAG = "LIGHTSCR";

/* Цвета — те же, что в полном макете. */
#define COL_BLUE_NEG   0x00007F   /* минус: приглушённый синий */
#define COL_BLUE       0x0000FF
#define COL_GREEN      0x00FF00
#define COL_CYAN       0x00F27F
#define COL_YELLOW     0xFFFF00
#define COL_RED        0xFF3333
#define COL_STALE      0x808080

/* Пороги ОЖ — как в hud_state/дашборде. */
#define TEMP_COLD    85
#define TEMP_NORMAL  98
#define TEMP_WARM   103
#define TEMP_HOT    110

/* Пороги «за бортом» — свои. */
#define OUT_COMFORT_LO  15
#define OUT_COMFORT_HI  21
#define OUT_WARM_HI     29

/* Раскладка. */
#define SCR_W  1024
#define SCR_H  600
#define BAR_T  LIGHT_BAR_THICK

static lv_obj_t *s_screen     = NULL;
static lv_obj_t *s_bar_consum = NULL;
static lv_obj_t *s_bar_fuel   = NULL;
static lv_obj_t *s_bar_cool   = NULL;
static lv_obj_t *s_bar_out    = NULL;
static lv_obj_t *s_lbl_consum = NULL;
static lv_obj_t *s_lbl_fuel   = NULL;
static lv_obj_t *s_lbl_speed  = NULL;
static lv_obj_t *s_lbl_rpm    = NULL;
static lv_obj_t *s_lbl_odo    = NULL;
static lv_obj_t *s_img_cat    = NULL;

/* ------------------------------------------------------------------------- */
/*  Цвета                                                                    */
/* ------------------------------------------------------------------------- */

static uint32_t color_coolant(int t)
{
    if (t < TEMP_COLD)   return COL_BLUE;
    if (t <= TEMP_NORMAL) return COL_GREEN;
    if (t <= TEMP_WARM)   return COL_CYAN;
    if (t <= TEMP_HOT)    return COL_YELLOW;
    return COL_RED;
}

static uint32_t color_outside(int t)
{
    if (t < 0)               return COL_BLUE_NEG;
    if (t < OUT_COMFORT_LO)  return COL_BLUE;
    if (t <= OUT_COMFORT_HI) return COL_GREEN;
    if (t <= OUT_WARM_HI)    return COL_YELLOW;
    return COL_RED;
}

/* ------------------------------------------------------------------------- */
/*  Построение                                                               */
/* ------------------------------------------------------------------------- */

static lv_obj_t *make_bar(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, w, h);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COL_GREEN), LV_PART_MAIN);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return bar;
}

static lv_obj_t *make_centered_label(lv_obj_t *parent, const lv_font_t *font,
                                     uint32_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, "");
    lv_obj_set_style_text_font(lbl, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), LV_PART_MAIN);
    /* Чёрная подложка: цифры должны читаться поверх полосы. */
    lv_obj_set_style_bg_opa(lbl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(lbl, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(lbl, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(lbl, 1, LV_PART_MAIN);
    return lbl;
}

lv_obj_t *light_screen_create(void)
{
    if (s_screen != NULL) {
        return s_screen;
    }

    s_screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_screen);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Верх: расход, растёт от центра ---- */
    s_bar_consum = make_bar(s_screen, 0, BAR_T);
    lv_obj_align(s_bar_consum, LV_ALIGN_TOP_MID, 0, 0);

    s_lbl_consum = make_centered_label(s_screen, &ui_font_BaseFont, COL_GREEN);
    lv_obj_align(s_lbl_consum, LV_ALIGN_TOP_MID, 0, 0);

    /* ---- Низ: бак ---- */
    s_bar_fuel = make_bar(s_screen, 0, BAR_T);
    lv_obj_align(s_bar_fuel, LV_ALIGN_BOTTOM_MID, 0, 0);

    s_lbl_fuel = make_centered_label(s_screen, &ui_font_BaseFont, COL_GREEN);
    lv_obj_align(s_lbl_fuel, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* ---- Борт слева: ОЖ, растёт вверх ---- */
    s_bar_cool = make_bar(s_screen, BAR_T, 0);
    lv_obj_align(s_bar_cool, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* ---- Борт справа: за бортом ---- */
    s_bar_out = make_bar(s_screen, BAR_T, 0);
    lv_obj_align(s_bar_out, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    /* ---- Центр: цифры на тех же местах, что в полном макете ---- */
    s_lbl_speed = lv_label_create(s_screen);
    lv_obj_set_pos(s_lbl_speed, 210, 310);
    lv_label_set_text(s_lbl_speed, "000");
    lv_obj_set_style_text_font(s_lbl_speed, &ui_font_Digital, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_lbl_speed, lv_color_hex(COL_STALE), LV_PART_MAIN);

    s_lbl_rpm = lv_label_create(s_screen);
    lv_obj_set_pos(s_lbl_rpm, 660, 320);
    lv_label_set_text(s_lbl_rpm, "0");
    lv_obj_set_style_text_font(s_lbl_rpm, &ui_font_SSaverFont, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_lbl_rpm, lv_color_hex(COL_STALE), LV_PART_MAIN);

    s_lbl_odo = lv_label_create(s_screen);
    lv_obj_set_pos(s_lbl_odo, 190, 545);
    lv_label_set_text(s_lbl_odo, "0 км");
    lv_obj_set_style_text_font(s_lbl_odo, &ui_font_BaseFont, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_lbl_odo, lv_color_hex(0x2196F3), LV_PART_MAIN);

    /* ---- Кот ---- */
    s_img_cat = lv_image_create(s_screen);
    lv_image_set_src(s_img_cat, &ui_img_red_cat_png);
    lv_obj_set_pos(s_img_cat, 450, 260);
    lv_obj_add_flag(s_img_cat, LV_OBJ_FLAG_HIDDEN);

    ESP_LOGI(TAG, "облегчённый экран создан");
    return s_screen;
}

lv_obj_t *light_screen_get(void)
{
    return s_screen;
}

/* ------------------------------------------------------------------------- */
/*  Обновление                                                               */
/* ------------------------------------------------------------------------- */

void light_screen_update(int speed, int rpm, int odo_km,
                         float lph, float l100, float fuel_l,
                         int coolant_c, int outside_c,
                         bool data_ok)
{
    if (s_screen == NULL) {
        return;
    }

    uint32_t col = data_ok ? COL_GREEN : COL_STALE;

    /* ---- Спидометр и обороты: формат как в полном макете ---- */
    char buf[32];
    snprintf(buf, sizeof(buf), "%03d", speed > 999 ? 999 : (speed < 0 ? 0 : speed));
    lv_label_set_text(s_lbl_speed, buf);

    snprintf(buf, sizeof(buf), "%d", rpm);
    lv_label_set_text(s_lbl_rpm, buf);

    snprintf(buf, sizeof(buf), "%d км", odo_km);
    lv_label_set_text(s_lbl_odo, buf);

    /* ---- Верх: расход, от центра в обе стороны ----
     * Нормировка: 0..30 л/ч на всю ширину.
     */
    float frac = lph / 30.0f;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    int w = (int)(frac * SCR_W);
    lv_obj_set_width(s_bar_consum, w);
    lv_obj_set_style_bg_color(s_bar_consum,
                              lv_color_hex(data_ok ? COL_CYAN : COL_STALE), LV_PART_MAIN);

    snprintf(buf, sizeof(buf), "%.1f л/ч  %.0f л/100", lph, l100);
    lv_label_set_text(s_lbl_consum, buf);
    lv_obj_set_style_text_color(s_lbl_consum, lv_color_hex(col), LV_PART_MAIN);

    /* ---- Низ: бак, от центра ---- */
    float ffrac = fuel_l / 55.0f;
    if (ffrac < 0.0f) ffrac = 0.0f;
    if (ffrac > 1.0f) ffrac = 1.0f;
    lv_obj_set_width(s_bar_fuel, (int)(ffrac * SCR_W));

    uint32_t fuel_col;
    if (!data_ok)          fuel_col = COL_STALE;
    else if (fuel_l <= 5)  fuel_col = COL_RED;
    else if (fuel_l <= 15) fuel_col = COL_YELLOW;
    else                   fuel_col = COL_GREEN;
    lv_obj_set_style_bg_color(s_bar_fuel, lv_color_hex(fuel_col), LV_PART_MAIN);

    snprintf(buf, sizeof(buf), "%.1f л", fuel_l);
    lv_label_set_text(s_lbl_fuel, buf);
    lv_obj_set_style_text_color(s_lbl_fuel, lv_color_hex(col), LV_PART_MAIN);

    /* ---- Борт слева: ОЖ, по модулю от 127, растёт вверх ---- */
    int cabs = coolant_c < 0 ? -coolant_c : coolant_c;
    if (cabs > LIGHT_TEMP_FULL) cabs = LIGHT_TEMP_FULL;
    int ch = (int)((float)cabs / (float)LIGHT_TEMP_FULL * (float)SCR_H);
    lv_obj_set_height(s_bar_cool, ch);
    lv_obj_set_style_bg_color(s_bar_cool,
                              lv_color_hex(data_ok ? color_coolant(coolant_c) : COL_STALE),
                              LV_PART_MAIN);

    /* ---- Борт справа: за бортом ---- */
    int oabs = outside_c < 0 ? -outside_c : outside_c;
    if (oabs > LIGHT_TEMP_FULL) oabs = LIGHT_TEMP_FULL;
    int oh = (int)((float)oabs / (float)LIGHT_TEMP_FULL * (float)SCR_H);
    lv_obj_set_height(s_bar_out, oh);
    lv_obj_set_style_bg_color(s_bar_out,
                              lv_color_hex(data_ok ? color_outside(outside_c) : COL_STALE),
                              LV_PART_MAIN);
}

void light_screen_set_cat_visible(bool visible)
{
    if (s_img_cat == NULL) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(s_img_cat, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_img_cat, LV_OBJ_FLAG_HIDDEN);
    }
}

void light_screen_set_cat_mode(uint8_t mode)
{
    static const lv_image_dsc_t *cats[4] = {
        &ui_img_red_cat_png,
        &ui_img_green_cat_png,
        &ui_img_yellow_cat_png,
        &ui_img_cyan_cat_png,
    };
    if (s_img_cat != NULL && mode < 4) {
        lv_image_set_src(s_img_cat, cats[mode]);
    }
}
