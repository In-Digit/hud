/*
 * refuel_panel — шторка заправки с цифровой клавиатурой.
 *
 * Компоновка (1024x400, выезжает снизу):
 *
 *   +-------------------------------------------------------------+
 *   | ЗАПРАВКА                                                    |
 *   | режим: сколько залил / сколько в баке                       |
 *   |                                                             |
 *   | [ ЛИТРЫ:  30        ]          7   8   9                    |
 *   | [ ОДОМЕТР: 197177   ]          4   5   6                    |
 *   |                                1   2   3                    |
 *   | [ ПОЛНЫЙ БАК ]                 C   0   <-                   |
 *   |                                                             |
 *   | [ ГОТОВО ]  [ ОТМЕТА ]                                      |
 *   +-------------------------------------------------------------+
 *
 * Поле выбирается касанием (подсвечивается). Цифры вводятся с клавиатуры:
 * набрать 197177 — шесть нажатий, а не тысяча нажатий «+10».
 *
 * Два режима, переключаются «ПОЛНЫЙ БАК»:
 *   выкл — вводится СКОЛЬКО ЗАЛИЛ, одометр скрыт;
 *   вкл  — вводится СКОЛЬКО СЕЙЧАС В БАКЕ и одометр в милях.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "refuel_panel.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"

#include "gui_assets.h"
#include "fuel_anchor.h"

static const char *TAG = "REFUEL";

#define PANEL_W       1024
#define PANEL_H       400
#define PANEL_Y_HIDE  600
#define PANEL_Y_SHOW  (600 - PANEL_H)

#define COLOR_BG      0x0A0F14
#define COLOR_ACCENT  0x00C8FF
#define COLOR_TEXT    0x9AA7B4
#define COLOR_FIELD   0x14202A
#define COLOR_ACTIVE  0x0A3A4A
#define COLOR_KEY     0x1E2A33
#define COLOR_OK      0x004400
#define COLOR_CANCEL  0x440000

typedef enum { FIELD_LITERS = 0, FIELD_ODO = 1 } field_t;

static lv_obj_t *s_panel      = NULL;
static lv_obj_t *s_lbl_mode   = NULL;
static lv_obj_t *s_box_liters = NULL;
static lv_obj_t *s_box_odo    = NULL;
static lv_obj_t *s_lbl_liters = NULL;
static lv_obj_t *s_lbl_odo    = NULL;
static lv_obj_t *s_btn_full   = NULL;
static lv_obj_t *s_lbl_full   = NULL;

static bool    s_visible   = false;
static bool    s_full_mode = false;
static field_t s_active    = FIELD_LITERS;

static uint32_t s_liters   = 0;    /* целые литры */
static uint32_t s_odo_mi   = 0;    /* целые мили */

/* ------------------------------------------------------------------------- */
/*  Отрисовка                                                                */
/* ------------------------------------------------------------------------- */

static void refresh(void)
{
    char buf[48];

    if (s_lbl_liters) {
        snprintf(buf, sizeof(buf), "%lu л", (unsigned long)s_liters);
        lv_label_set_text(s_lbl_liters, buf);
    }
    if (s_lbl_odo) {
        snprintf(buf, sizeof(buf), "%lu миль", (unsigned long)s_odo_mi);
        lv_label_set_text(s_lbl_odo, buf);
    }

    /* Подсветка активного поля */
    if (s_box_liters) {
        lv_obj_set_style_bg_color(s_box_liters,
            lv_color_hex(s_active == FIELD_LITERS ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_liters,
            lv_color_hex(s_active == FIELD_LITERS ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }
    if (s_box_odo) {
        lv_obj_set_style_bg_color(s_box_odo,
            lv_color_hex(s_active == FIELD_ODO ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_odo,
            lv_color_hex(s_active == FIELD_ODO ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }

    /* Режим */
    if (s_lbl_mode) {
        lv_label_set_text(s_lbl_mode,
            s_full_mode ? "вводится: СКОЛЬКО СЕЙЧАС В БАКЕ"
                        : "вводится: СКОЛЬКО ЗАЛИЛ");
        lv_obj_set_style_text_color(s_lbl_mode,
            lv_color_hex(s_full_mode ? 0x00FF66 : COLOR_ACCENT), LV_PART_MAIN);
    }

    if (s_btn_full) {
        lv_obj_set_style_bg_color(s_btn_full,
            lv_color_hex(s_full_mode ? 0x006600 : COLOR_KEY), LV_PART_MAIN);
    }
    if (s_lbl_full) {
        lv_obj_set_style_text_color(s_lbl_full,
            lv_color_hex(s_full_mode ? 0x00FF66 : COLOR_TEXT), LV_PART_MAIN);
    }

    /* Одометр нужен только в режиме инициализации. */
    if (s_box_odo) {
        if (s_full_mode) {
            lv_obj_remove_flag(s_box_odo, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_box_odo, LV_OBJ_FLAG_HIDDEN);
            if (s_active == FIELD_ODO) {
                s_active = FIELD_LITERS;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Ввод                                                                     */
/* ------------------------------------------------------------------------- */

static void input_digit(int d)
{
    if (s_active == FIELD_LITERS) {
        s_liters = s_liters * 10 + (uint32_t)d;
        if (s_liters > 99) s_liters = 99;          /* бак 55 л, 99 с запасом */
    } else {
        s_odo_mi = s_odo_mi * 10 + (uint32_t)d;
        if (s_odo_mi > 999999) s_odo_mi = 999999;
    }
    refresh();
}

static void input_backspace(void)
{
    if (s_active == FIELD_LITERS) {
        s_liters /= 10;
    } else {
        s_odo_mi /= 10;
    }
    refresh();
}

static void input_clear(void)
{
    if (s_active == FIELD_LITERS) {
        s_liters = 0;
    } else {
        s_odo_mi = 0;
    }
    refresh();
}

/* ------------------------------------------------------------------------- */
/*  Обработчики                                                              */
/* ------------------------------------------------------------------------- */

static void on_digit(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    input_digit(d);
}

static void on_backspace(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    input_backspace();
}

static void on_clear(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    input_clear();
}

static void on_select_liters(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_LITERS;
    refresh();
}

static void on_select_odo(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_ODO;
    refresh();
}

static void on_full_toggle(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_full_mode = !s_full_mode;
    refresh();
}

static refuel_confirm_cb_t s_confirm_cb = NULL;

void refuel_panel_set_confirm_cb(refuel_confirm_cb_t cb)
{
    s_confirm_cb = cb;
}

static void on_ok(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

    esp_err_t err;
    if (s_full_mode) {
        err = fuel_anchor_set((float)s_liters, (float)s_odo_mi);
        ESP_LOGI(TAG, "инициализация: %lu л в баке, %lu миль",
                 (unsigned long)s_liters, (unsigned long)s_odo_mi);
    } else {
        err = fuel_anchor_refuel((float)s_liters);
        ESP_LOGI(TAG, "заправка: +%lu л", (unsigned long)s_liters);
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "не сохранилось: %s", esp_err_to_name(err));
    }

    if (s_confirm_cb) {
        s_confirm_cb(s_full_mode, (float)s_liters, (float)s_odo_mi);
    }

    refuel_panel_hide();
}

static void on_cancel(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    refuel_panel_hide();
}

/* ------------------------------------------------------------------------- */
/*  Помощники рисования                                                      */
/* ------------------------------------------------------------------------- */

static lv_obj_t *make_key(lv_obj_t *parent, const char *text, int x, int y,
                          int w, int h, uint32_t bg, uint32_t fg,
                          lv_event_cb_t cb, void *user)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);

    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    }
    return btn;
}

static lv_obj_t *make_field(lv_obj_t *parent, int x, int y, int w, int h,
                            const char *caption, lv_event_cb_t cb,
                            lv_obj_t **out_label)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, w, h);
    lv_obj_set_pos(box, x, y);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(box, lv_color_hex(COLOR_FIELD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_hex(0x203040), LV_PART_MAIN);
    lv_obj_set_style_radius(box, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *cap = lv_label_create(box);
    lv_label_set_text(cap, caption);
    lv_obj_set_pos(cap, 14, 8);
    lv_obj_set_style_text_font(cap, &ui_font_BaseFont16, LV_PART_MAIN);
    lv_obj_set_style_text_color(cap, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);

    lv_obj_t *val = lv_label_create(box);
    lv_label_set_text(val, "0");
    lv_obj_set_pos(val, 14, 32);
    lv_obj_set_style_text_font(val, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(val, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);

    if (out_label) {
        *out_label = val;
    }
    return box;
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t refuel_panel_create(void)
{
    if (s_panel != NULL) {
        return ESP_OK;
    }

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_panel, PANEL_W, PANEL_H);
    lv_obj_set_pos(s_panel, 0, PANEL_Y_HIDE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(COLOR_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_panel, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_panel, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);

    /* ---- Заголовок ---- */
    lv_obj_t *title = lv_label_create(s_panel);
    lv_label_set_text(title, "ЗАПРАВКА");
    lv_obj_set_pos(title, 30, 10);
    lv_obj_set_style_text_font(title, &ui_font_BaseFont, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);

    s_lbl_mode = lv_label_create(s_panel);
    lv_obj_set_pos(s_lbl_mode, 30, 44);
    lv_obj_set_style_text_font(s_lbl_mode, &ui_font_BaseFont16, LV_PART_MAIN);

    /* ---- Поля ввода (левая колонка) ---- */
    s_box_liters = make_field(s_panel, 30, 80, 420, 64, "ЛИТРЫ",
                              on_select_liters, &s_lbl_liters);
    s_box_odo    = make_field(s_panel, 30, 152, 420, 64, "ОДОМЕТР (МИЛИ)",
                              on_select_odo, &s_lbl_odo);

    /* ---- Галочка «полный бак» ---- */
    s_btn_full = make_key(s_panel, "", 30, 224, 420, 52, COLOR_KEY, 0x000000,
                          on_full_toggle, NULL);
    s_lbl_full = lv_label_create(s_btn_full);
    lv_label_set_text(s_lbl_full, "ПОЛНЫЙ БАК / ИНИЦИАЛИЗАЦИЯ");
    lv_obj_center(s_lbl_full);
    lv_obj_set_style_text_font(s_lbl_full, &ui_font_BaseFont16, LV_PART_MAIN);

    /* ---- Готово / отмена ---- */
    make_key(s_panel, "ГОТОВО", 30, 290, 200, 56, COLOR_OK, 0x00FF66, on_ok, NULL);
    make_key(s_panel, "ОТМЕНА", 250, 290, 200, 56, COLOR_CANCEL, 0xFF5555, on_cancel, NULL);

    /* ---- Цифровая клавиатура (правая колонка) ---- */
    /* 3 колонки x 4 строки */
    const int kx0 = 500, ky0 = 80, kw = 130, kh = 68, gap = 14;
    struct { const char *t; int d; lv_event_cb_t cb; } keys[12] = {
        { "1", 1, on_digit }, { "2", 2, on_digit }, { "3", 3, on_digit },
        { "4", 4, on_digit }, { "5", 5, on_digit }, { "6", 6, on_digit },
        { "7", 7, on_digit }, { "8", 8, on_digit }, { "9", 9, on_digit },
        { "C", 0, on_clear }, { "0", 0, on_digit }, { "<", 0, on_backspace },
    };

    for (int i = 0; i < 12; i++) {
        int col = i % 3;
        int row = i / 3;
        int x = kx0 + col * (kw + gap);
        int y = ky0 + row * (kh + gap);

        uint32_t bg = COLOR_KEY;
        uint32_t fg = COLOR_ACCENT;
        if (keys[i].cb == on_clear)       { bg = 0x442200; fg = 0xFFAA00; }
        else if (keys[i].cb == on_backspace) { bg = 0x442200; fg = 0xFFAA00; }

        make_key(s_panel, keys[i].t, x, y, kw, kh, bg, fg,
                 keys[i].cb, (void *)(intptr_t)keys[i].d);
    }

    refresh();
    ESP_LOGI(TAG, "шторка создана (клавиатура)");
    return ESP_OK;
}

void refuel_panel_show(void)
{
    if (s_panel == NULL) {
        return;
    }

    /* Начальные значения из якоря, если он есть. */
    float cur = 0.0f;
    s_liters = fuel_anchor_get_liters(&cur) ? (uint32_t)(cur + 0.5f) : 0;

    uint32_t odo = 0;
    s_odo_mi = fuel_anchor_get_odo(&odo) ? (uint32_t)((float)odo / MILES_TO_KM + 0.5f) : 0;

    s_full_mode = false;
    s_active = FIELD_LITERS;
    refresh();

    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(s_panel, PANEL_Y_HIDE);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_values(&a, PANEL_Y_HIDE, PANEL_Y_SHOW);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    s_visible = true;
    ESP_LOGI(TAG, "шторка показана");
}

void refuel_panel_hide(void)
{
    if (s_panel == NULL || !s_visible) {
        return;
    }
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    s_visible = false;
    ESP_LOGI(TAG, "шторка скрыта");
}

bool refuel_panel_is_visible(void)
{
    return s_visible;
}

bool refuel_panel_handle_touch(void)
{
    return s_visible;
}
