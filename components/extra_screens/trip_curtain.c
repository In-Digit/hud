/*
 * trip_curtain — шторка «детали поездки» (открывается свайпом вниз).
 *
 * ПОКАЗЫВАЕТ ДВА БЛОКА:
 *   ПОЕЗДКА — от запуска мотора до 15 мин после остановки. Переживает
 *             перезагрузку HUD (состояние в NVS).
 *   ЗАЕЗД   — текущий непрерывный период с работающим мотором.
 *
 * Данные — от компонента trip, который считает дельты монотонных
 * счётчиков роутера (fuel_consumed_ml, distance_m).
 *
 * Без прокрутки: всё помещается целиком.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extra_screens.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"

#include "gui_assets.h"
#include "ui_common.h"
#include "trip.h"

static const char *TAG = "TRIPCURT";

#define C_BG      0x0A0F14
#define C_ACCENT  0x00C8FF
#define C_TEXT    0x9AA7B4
#define C_VALUE   0x00FF66
#define C_DIM     0x556677
#define C_ROW_BG  0x121C26

static lv_obj_t *s_curtain = NULL;

/* Метки значений */
static lv_obj_t *s_lbl_title   = NULL;
static lv_obj_t *s_lbl_status  = NULL;
static lv_obj_t *s_lbl_start   = NULL;

/* Поездка */
static lv_obj_t *s_v_trip_dur  = NULL;
static lv_obj_t *s_v_trip_dist = NULL;
static lv_obj_t *s_v_trip_avg  = NULL;
static lv_obj_t *s_v_trip_max  = NULL;
static lv_obj_t *s_v_trip_l100 = NULL;
static lv_obj_t *s_v_trip_fuel = NULL;
static lv_obj_t *s_v_trip_move = NULL;
static lv_obj_t *s_v_trip_idle = NULL;
static lv_obj_t *s_v_trip_cost = NULL;
static lv_obj_t *s_lbl_manual  = NULL;
static lv_obj_t *s_btn_start   = NULL;

/* Заезд */
static lv_obj_t *s_v_drive_dur = NULL;
static lv_obj_t *s_v_drive_dist = NULL;
static lv_obj_t *s_v_drive_avg = NULL;
static lv_obj_t *s_v_drive_fuel = NULL;

/* ------------------------------------------------------------------------- */

static lv_obj_t *mk_text(lv_obj_t *parent, const char *text, int x, int y,
                         const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

/* Кнопка с текстом. */
static lv_obj_t *mk_text_button(lv_obj_t *parent, const char *text,
                                int x, int y, int w, int h,
                                uint32_t bg, uint32_t fg,
                                lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    }
    ui_common_apply_pressed(btn);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg), LV_PART_MAIN);

    return btn;
}

/* Строка «подпись — значение» в колонке. */
static lv_obj_t *mk_row(lv_obj_t *parent, int x, int y, int w,
                        const char *caption, lv_obj_t **out_val)
{
    lv_obj_t *cap = mk_text(parent, caption, x, y, &ui_font_BaseFont16, C_TEXT);

    lv_obj_t *val = mk_text(parent, "—", x + w - 180, y, &ui_font_BaseFont16, C_VALUE);
    lv_obj_set_width(val, 180);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    if (out_val) {
        *out_val = val;
    }
    return cap;
}

/* ------------------------------------------------------------------------- */
/*  Форматирование                                                           */
/* ------------------------------------------------------------------------- */

static void fmt_dur(char *buf, size_t n, uint32_t sec)
{
    uint32_t h = sec / 3600;
    uint32_t m = (sec / 60) % 60;
    if (h > 0) {
        snprintf(buf, n, "%lu ч %02lu мин", (unsigned long)h, (unsigned long)m);
    } else {
        snprintf(buf, n, "%lu мин", (unsigned long)m);
    }
}

static void set_val(lv_obj_t *lbl, const char *text)
{
    if (lbl != NULL) {
        lv_label_set_text(lbl, text);
    }
}

/* ------------------------------------------------------------------------- */
/*  Закрытие                                                                 */
/* ------------------------------------------------------------------------- */

static void hide_anim_cb(lv_anim_t *a)
{
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj != NULL) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_close(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || s_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    /* Уезжает ВВЕРХ: приезжала сверху (свайп вниз) — движение за пальцем. */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_curtain);
    lv_anim_set_values(&a, 0, -h);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_set_ready_cb(&a, hide_anim_cb);
    lv_anim_start(&a);

    ESP_LOGI(TAG, "шторка поездки уезжает вверх");
}

/* ------------------------------------------------------------------------- */
/*  Обновление                                                               */
/* ------------------------------------------------------------------------- */

/* НАЧАТЬ поездку вручную. */
static void on_trip_start(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    if (trip_start_manual() == ESP_OK) {
        ESP_LOGW(TAG, "поездка начата вручную");
    }
    trip_curtain_update();
}

/* ЗАВЕРШИТЬ поездку вручную. */
static void on_trip_finish(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    trip_finish_manual();
    ESP_LOGW(TAG, "поездка завершена вручную");
    trip_curtain_update();
}

void trip_curtain_update(void)
{
    if (s_curtain == NULL || lv_obj_has_flag(s_curtain, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }

    char buf[64];

    trip_stats_t t, d;
    trip_get_stats(&t);
    trip_get_drive(&d);

    /* ---- Заголовок и статус ---- */
    snprintf(buf, sizeof(buf), "ПОЕЗДКА #%lu", (unsigned long)trip_number());
    set_val(s_lbl_title, buf);

    bool manual = trip_is_manual();

    if (trip_is_active()) {
        if (t.valid) {
            snprintf(buf, sizeof(buf), "идёт · заезд %lu%s",
                     (unsigned long)trip_drive_number(),
                     manual ? " · РУЧНАЯ" : "");
        } else {
            snprintf(buf, sizeof(buf), "идёт · ждём данные роутера");
        }
        lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(C_VALUE), LV_PART_MAIN);
    } else {
        snprintf(buf, sizeof(buf), "нет активной поездки");
        lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(C_DIM), LV_PART_MAIN);
    }
    set_val(s_lbl_status, buf);

    /* Ручная поездка: предупреждаем, что сама не закроется. */
    if (s_lbl_manual) {
        if (manual) {
            lv_label_set_text(s_lbl_manual, "закроется только кнопкой");
            lv_obj_set_style_text_color(s_lbl_manual, lv_color_hex(0xFFAA00), LV_PART_MAIN);
        } else {
            lv_label_set_text(s_lbl_manual, "");
        }
    }

    /* Кнопка НАЧАТЬ нужна только когда поездки нет. */
    if (s_btn_start) {
        if (trip_is_active()) {
            lv_obj_add_flag(s_btn_start, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(s_btn_start, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* ---- Время старта ---- */
    uint32_t start = trip_start_utc();
    if (start > 0 && trip_is_active()) {
        time_t loc = (time_t)start + 3 * 3600;   /* Москва */
        struct tm tm;
        gmtime_r(&loc, &tm);
        snprintf(buf, sizeof(buf), "старт %02d.%02d в %02d:%02d",
                 tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
    } else {
        buf[0] = 0;
    }
    set_val(s_lbl_start, buf);

    /* ---- Поездка ---- */
    if (t.valid) {
        fmt_dur(buf, sizeof(buf), t.duration_sec);
        set_val(s_v_trip_dur, buf);

        snprintf(buf, sizeof(buf), "%.1f км", (double)t.distance_m / 1000.0);
        set_val(s_v_trip_dist, buf);

        snprintf(buf, sizeof(buf), "%.0f км/ч", (double)t.avg_speed);
        set_val(s_v_trip_avg, buf);

        snprintf(buf, sizeof(buf), "%lu км/ч", (unsigned long)t.max_speed);
        set_val(s_v_trip_max, buf);

        if (t.l100 > 0.1f) {
            snprintf(buf, sizeof(buf), "%.1f л/100", (double)t.l100);
        } else {
            snprintf(buf, sizeof(buf), "—");
        }
        set_val(s_v_trip_l100, buf);

        snprintf(buf, sizeof(buf), "%.2f л", (double)t.fuel_ml / 1000.0);
        set_val(s_v_trip_fuel, buf);

        fmt_dur(buf, sizeof(buf), t.moving_sec);
        set_val(s_v_trip_move, buf);

        fmt_dur(buf, sizeof(buf), t.idle_sec);
        set_val(s_v_trip_idle, buf);

        if (t.cost > 0.5f) {
            snprintf(buf, sizeof(buf), "%.0f руб", (double)t.cost);
        } else {
            snprintf(buf, sizeof(buf), "—");
        }
        set_val(s_v_trip_cost, buf);
    } else {
        set_val(s_v_trip_dur, "—");
        set_val(s_v_trip_dist, "—");
        set_val(s_v_trip_avg, "—");
        set_val(s_v_trip_max, "—");
        set_val(s_v_trip_l100, "—");
        set_val(s_v_trip_fuel, "—");
        set_val(s_v_trip_move, "—");
        set_val(s_v_trip_idle, "—");
        set_val(s_v_trip_cost, "—");
    }

    /* ---- Заезд ---- */
    if (d.valid) {
        fmt_dur(buf, sizeof(buf), d.duration_sec);
        set_val(s_v_drive_dur, buf);

        snprintf(buf, sizeof(buf), "%.1f км", (double)d.distance_m / 1000.0);
        set_val(s_v_drive_dist, buf);

        snprintf(buf, sizeof(buf), "%.0f км/ч", (double)d.avg_speed);
        set_val(s_v_drive_avg, buf);

        snprintf(buf, sizeof(buf), "%.2f л", (double)d.fuel_ml / 1000.0);
        set_val(s_v_drive_fuel, buf);
    } else {
        set_val(s_v_drive_dur, "мотор заглушен");
        set_val(s_v_drive_dist, "—");
        set_val(s_v_drive_avg, "—");
        set_val(s_v_drive_fuel, "—");
    }
}

/* ------------------------------------------------------------------------- */
/*  Создание                                                                 */
/* ------------------------------------------------------------------------- */

lv_obj_t *create_trip_details_curtain(void)
{
    lv_display_t *disp = lv_display_get_default();
    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (w <= 0) w = 1024;
    if (h <= 0) h = 600;

    s_curtain = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_curtain);
    lv_obj_remove_flag(s_curtain, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(s_curtain, 0, LV_PART_MAIN);
    lv_obj_set_size(s_curtain, w, h);
    lv_obj_set_pos(s_curtain, 0, 0);
    lv_obj_set_style_bg_color(s_curtain, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_curtain, LV_OPA_COVER, LV_PART_MAIN);

    /* ---- Заголовок ---- */
    s_lbl_title = mk_text(s_curtain, "ПОЕЗДКА", 30, 14,
                          &ui_font_BaseFont20, C_ACCENT);

    s_lbl_status = mk_text(s_curtain, "—", 30, 50,
                           &ui_font_BaseFont16, C_VALUE);

    s_lbl_start = mk_text(s_curtain, "", 30, 76,
                          &ui_font_BaseFont16, C_DIM);

    s_lbl_manual = mk_text(s_curtain, "", 400, 50,
                           &ui_font_BaseFont16, 0xFFAA00);

    /* ---- Левая колонка: ПОЕЗДКА ---- */
    lv_obj_t *lp = lv_obj_create(s_curtain);
    lv_obj_remove_style_all(lp);
    lv_obj_remove_flag(lp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(lp, 30, 116);
    lv_obj_set_size(lp, 470, 360);
    lv_obj_set_style_bg_color(lp, lv_color_hex(C_ROW_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(lp, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(lp, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(lp, 20, LV_PART_MAIN);

    mk_text(lp, "ПОЕЗДКА", 0, 0, &ui_font_BaseFont16, C_ACCENT);

    int y = 44;
    const int step = 38;   /* 8 строк должны влезть в панель до кнопок */
    mk_row(lp, 0, y, 430, "Длительность", &s_v_trip_dur);       y += step;
    mk_row(lp, 0, y, 430, "Пробег",       &s_v_trip_dist);      y += step;
    mk_row(lp, 0, y, 430, "Средняя",      &s_v_trip_avg);       y += step;
    mk_row(lp, 0, y, 430, "Максимальная", &s_v_trip_max);       y += step;
    mk_row(lp, 0, y, 430, "Расход",       &s_v_trip_l100);      y += step;
    mk_row(lp, 0, y, 430, "Израсходовано",&s_v_trip_fuel);      y += step;
    mk_row(lp, 0, y, 430, "В движении",   &s_v_trip_move);      y += step;
    mk_row(lp, 0, y, 430, "На стоянке",   &s_v_trip_idle);

    /* ---- Правая колонка: ЗАЕЗД ---- */
    lv_obj_t *rp = lv_obj_create(s_curtain);
    lv_obj_remove_style_all(rp);
    lv_obj_remove_flag(rp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(rp, 524, 116);
    lv_obj_set_size(rp, 470, 290);
    lv_obj_set_style_bg_color(rp, lv_color_hex(C_ROW_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rp, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(rp, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(rp, 20, LV_PART_MAIN);

    mk_text(rp, "ТЕКУЩИЙ ЗАЕЗД", 0, 0, &ui_font_BaseFont16, C_ACCENT);

    y = 44;
    mk_row(rp, 0, y, 430, "Длительность", &s_v_drive_dur);   y += step;
    mk_row(rp, 0, y, 430, "Пробег",       &s_v_drive_dist);  y += step;
    mk_row(rp, 0, y, 430, "Средняя",      &s_v_drive_avg);   y += step;
    mk_row(rp, 0, y, 430, "Израсходовано",&s_v_drive_fuel);   y += step;
    mk_row(rp, 0, y, 430, "Стоимость",    &s_v_trip_cost);

    /* ---- Нижний ряд кнопок ---- */
    const int by = h - 104;
    const int bh = 66;

    /* НАЧАТЬ: видна только когда поездки нет. */
    s_btn_start = mk_text_button(s_curtain, "НАЧАТЬ ПОЕЗДКУ",
                                 30, by, 300, bh,
                                 0x004400, 0x00FF66, on_trip_start);

    /* ЗАВЕРШИТЬ: закрывает текущую поездку вручную. */
    mk_text_button(s_curtain, "ЗАВЕРШИТЬ ПОЕЗДКУ",
                   350, by, 320, bh,
                   0x443300, 0xFFAA00, on_trip_finish);

    /* ЗАКРЫТЬ: просто убрать шторку, поездку не трогает. */
    mk_text_button(s_curtain, "ЗАКРЫТЬ",
                   690, by, 300, bh,
                   0x442222, 0xFF8888, on_close);

    lv_obj_add_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "шторка поездки создана");
    return s_curtain;
}

/* Показ: выезжает сверху вниз (движение за пальцем при свайпе вниз). */
void trip_curtain_show(void)
{
    if (s_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    trip_curtain_update();      /* заполнить до показа — без мигания */

    lv_obj_set_pos(s_curtain, 0, -h);
    lv_obj_remove_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_curtain);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_curtain);
    lv_anim_set_values(&a, -h, 0);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    ESP_LOGI(TAG, "шторка поездки приезжает сверху");
}
