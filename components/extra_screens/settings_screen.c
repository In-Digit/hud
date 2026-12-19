/*
 * settings_screen — экран настроек.
 *
 * СОСТАВ (согласовано 2026-12-12, только необходимое):
 *   1. Громкость звуков
 *   2. Поправка на резину: профили (алиас + скорости HUD/GPS)
 *   3. Сброс ожидания непришедшего чека
 *   4. Инициализация бака (литры + одометр в милях)
 *
 * Всё остальное (пороги, цвета, шкалы) настраивается на ПК через
 * ui_config.json или отдельными механизмами — в машине это не нужно.
 *
 * ПРОКРУТКИ НЕТ. Числовой ввод — всплывающая клавиатура по касанию поля.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extra_screens.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "gui_assets.h"
#include "ui_common.h"
#include "sound.h"
#include "tires.h"
#include "udp_cmd.h"
#include "refuel_flow.h"
#include "logger.h"
#include "trip.h"
#include "ota_update.h"
#include "data_source.h"

static const char *TAG = "SETTINGS";

/* ---- Оформление (как в шторке заправки) ---- */
#define C_BG      0x0A0F14
#define C_ACCENT  0x00C8FF
#define C_TEXT    0x9AA7B4
#define C_FIELD   0x14202A
#define C_KEY     0x1E2A33
#define C_OK      0x004400
#define C_OK_FG   0x00FF66
#define C_WARN    0x442200
#define C_WARN_FG 0xFFAA00
#define C_DIM     0x556677

/* ---- Какое поле вводим ---- */
typedef enum {
    FIELD_NONE = 0,
    FIELD_TIRE_HUD,
    FIELD_TIRE_GPS,
    FIELD_INIT_LITERS,
    FIELD_INIT_ODO,
} edit_field_t;

static lv_obj_t *s_scr        = NULL;
static lv_obj_t *s_lbl_vol    = NULL;
static lv_obj_t *s_dd_profile = NULL;
static lv_obj_t *s_box_hud    = NULL;
static lv_obj_t *s_box_gps    = NULL;
static lv_obj_t *s_lbl_hud    = NULL;
static lv_obj_t *s_lbl_gps    = NULL;
static lv_obj_t *s_lbl_pend   = NULL;
static lv_obj_t *s_lbl_log    = NULL;
static lv_obj_t *s_lbl_fw     = NULL;
static lv_obj_t *s_btn_ota    = NULL;
static lv_obj_t *s_bar_ota    = NULL;
static lv_obj_t *s_box_liters = NULL;
static lv_obj_t *s_lbl_liters = NULL;
static lv_obj_t *s_box_odo    = NULL;
static lv_obj_t *s_lbl_odo    = NULL;

/* Клавиатура */
static lv_obj_t *s_kbd        = NULL;
static lv_obj_t *s_kbd_value  = NULL;
static edit_field_t s_editing = FIELD_NONE;
static uint32_t s_buf         = 0;

/* Значения полей резины */
static uint32_t s_tire_hud = 100;
static uint32_t s_tire_gps = 110;
static uint32_t s_init_l  = 0;
static uint32_t s_init_odo = 0;

/* ========================================================================= */
/*  Мелкие помощники                                                         */
/* ========================================================================= */

static lv_obj_t *mk_label(lv_obj_t *parent, const char *text, int x, int y,
                          const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

static lv_obj_t *mk_button(lv_obj_t *parent, const char *text,
                           int x, int y, int w, int h,
                           uint32_t bg, uint32_t fg,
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
    ui_common_apply_pressed(btn);
    return btn;
}

/* Поле ввода: касание открывает клавиатуру. */
static lv_obj_t *mk_field(lv_obj_t *parent, int x, int y, int w, int h,
                          lv_event_cb_t cb, void *user, lv_obj_t **out_lbl)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, w, h);
    lv_obj_set_pos(box, x, y);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(box, lv_color_hex(C_FIELD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 8, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_hex(0x2A3A48), LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(box);
    lv_label_set_text(lbl, "0");
    lv_obj_center(lbl);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(C_ACCENT), LV_PART_MAIN);

    if (cb) {
        lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, user);
    }
    ui_common_apply_pressed(box);
    if (out_lbl) {
        *out_lbl = lbl;
    }
    return box;
}

/* ========================================================================= */
/*  Обновление отображения                                                   */
/* ========================================================================= */

static void refresh(void)
{
    char buf[48];

    if (s_lbl_vol) {
        snprintf(buf, sizeof(buf), "%u%%", (unsigned)sound_get_volume());
        lv_label_set_text(s_lbl_vol, buf);
    }
    if (s_lbl_hud) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_tire_hud);
        lv_label_set_text(s_lbl_hud, buf);
    }
    if (s_lbl_gps) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_tire_gps);
        lv_label_set_text(s_lbl_gps, buf);
    }
    if (s_lbl_liters) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_init_l);
        lv_label_set_text(s_lbl_liters, buf);
    }
    if (s_lbl_odo) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_init_odo);
        lv_label_set_text(s_lbl_odo, buf);
    }
    if (s_lbl_fw && !ota_update_is_running()) {
        uint32_t fw_sz = ota_update_file_size();
        if (fw_sz > 0) {
            if (fw_sz > 1024 * 1024) {
                snprintf(buf, sizeof(buf), "FW.BIN  %.1f МБ", (double)fw_sz / (1024.0 * 1024.0));
            } else {
                snprintf(buf, sizeof(buf), "FW.BIN  %lu КБ", (unsigned long)(fw_sz / 1024));
            }
            lv_label_set_text(s_lbl_fw, buf);
            lv_obj_set_style_text_color(s_lbl_fw, lv_color_hex(C_ACCENT), LV_PART_MAIN);
        } else {
            lv_label_set_text(s_lbl_fw, "FW.BIN нет");
            lv_obj_set_style_text_color(s_lbl_fw, lv_color_hex(C_DIM), LV_PART_MAIN);
        }
    }

    if (s_lbl_log) {
        long sz = logger_file_size();
        if (sz < 0) {
            lv_label_set_text(s_lbl_log, "нет файла");
        } else if (sz > 1024 * 1024) {
            snprintf(buf, sizeof(buf), "%.1f МБ", (double)sz / (1024.0 * 1024.0));
            lv_label_set_text(s_lbl_log, buf);
        } else {
            snprintf(buf, sizeof(buf), "%ld КБ", sz / 1024);
            lv_label_set_text(s_lbl_log, buf);
        }
    }

    if (s_lbl_pend) {
        if (refuel_flow_is_pending()) {
            lv_label_set_text(s_lbl_pend, "ЖДЁМ ЧЕК");
            lv_obj_set_style_text_color(s_lbl_pend, lv_color_hex(C_WARN_FG), LV_PART_MAIN);
        } else {
            lv_label_set_text(s_lbl_pend, "нет");
            lv_obj_set_style_text_color(s_lbl_pend, lv_color_hex(0x556677), LV_PART_MAIN);
        }
    }
}

/* ========================================================================= */
/*  Клавиатура                                                               */
/* ========================================================================= */

static void kbd_update_value(void)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_buf);
    lv_label_set_text(s_kbd_value, buf);
}

static void kbd_close(void)
{
    if (s_kbd) {
        lv_obj_add_flag(s_kbd, LV_OBJ_FLAG_HIDDEN);
    }
    s_editing = FIELD_NONE;
    s_buf = 0;
}

static void on_kbd_ok(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    switch (s_editing) {
    case FIELD_TIRE_HUD:    s_tire_hud = s_buf; break;
    case FIELD_TIRE_GPS:    s_tire_gps = s_buf; break;
    case FIELD_INIT_LITERS: s_init_l  = s_buf;  break;
    case FIELD_INIT_ODO:    s_init_odo = s_buf; break;
    default: break;
    }

    ESP_LOGI(TAG, "ввод завершён: поле=%d значение=%lu",
             (int)s_editing, (unsigned long)s_buf);
    kbd_close();
    refresh();
}

static void on_kbd_cancel(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        kbd_close();
    }
}

static void on_kbd_digit(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_buf > 999999) {
        return;
    }
    s_buf = s_buf * 10 + (uint32_t)d;
    kbd_update_value();
}

static void on_kbd_clear(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        s_buf = 0;
        kbd_update_value();
    }
}

static void on_kbd_backspace(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        s_buf /= 10;
        kbd_update_value();
    }
}

static void kbd_open(edit_field_t field, uint32_t initial)
{
    s_editing = field;
    s_buf = initial;
    kbd_update_value();
    lv_obj_remove_flag(s_kbd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_kbd);
}

static void on_tap_tire_hud(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        kbd_open(FIELD_TIRE_HUD, s_tire_hud);
    }
}

static void on_tap_tire_gps(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        kbd_open(FIELD_TIRE_GPS, s_tire_gps);
    }
}

static void on_tap_init_liters(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        kbd_open(FIELD_INIT_LITERS, s_init_l);
    }
}

static void on_tap_init_odo(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        kbd_open(FIELD_INIT_ODO, s_init_odo);
    }
}

/* ========================================================================= */
/*  Действия                                                                 */
/* ========================================================================= */

static void on_vol_minus(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int v = (int)sound_get_volume() - 5;
    if (v < 0) v = 0;
    sound_set_volume((uint8_t)v);
    refresh();
}

static void on_vol_plus(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int v = (int)sound_get_volume() + 5;
    if (v > 100) v = 100;
    sound_set_volume((uint8_t)v);
    refresh();
}

/* Выбор профиля: подставляем его скорости в поля (роутеру пока не шлём). */
static void on_profile_changed(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    uint32_t idx = lv_dropdown_get_selected(s_dd_profile);
    const tire_profile_t *p = tires_get((int)idx);
    if (p == NULL) {
        return;
    }

    s_tire_hud = p->speed_hud;
    s_tire_gps = p->speed_gps;
    refresh();
    ESP_LOGI(TAG, "профиль '%s' подставлен: HUD %u / GPS %u",
             p->alias, (unsigned)p->speed_hud, (unsigned)p->speed_gps);
}

/* Применить резину: отправляем скорости роутеру, он посчитает k_tire. */
static void on_tire_apply(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    if (s_tire_hud == 0) {
        ESP_LOGW(TAG, "скорость HUD = 0 — применять нечего");
        return;
    }

    esp_err_t err = udp_cmd_tire_calib((uint16_t)s_tire_hud,
                                       (uint16_t)s_tire_gps);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "резина отправлена: HUD %lu / GPS %lu -> x%.4f",
                 (unsigned long)s_tire_hud, (unsigned long)s_tire_gps,
                 (double)s_tire_gps / (double)s_tire_hud);

        /* Сохраняем в профиль, чтобы в следующий раз подставилось. */
        uint32_t idx = lv_dropdown_get_selected(s_dd_profile);
        const tire_profile_t *p = tires_get((int)idx);
        if (p != NULL) {
            tires_save(p->alias, (uint16_t)s_tire_hud, (uint16_t)s_tire_gps);
        }
    } else {
        ESP_LOGW(TAG, "резина не отправлена: %s", esp_err_to_name(err));
    }
}

/* Сброс ожидания непришедшего чека. */
static void on_pending_reset(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    refuel_flow_reset();
    ESP_LOGI(TAG, "ожидание чека сброшено, канистра восполнена");
    refresh();
}

/* Инициализация бака: литры + одометр в МИЛЯХ (как на приборке). */
static void on_init_apply(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    if (s_init_l == 0 && s_init_odo == 0) {
        ESP_LOGW(TAG, "инициализация: нечего отправлять");
        return;
    }

    /* Бак — точное значение. Одометр отправляется вместе с заправкой:
     * для этого шлём tank_init и следом refuel с нулём литров? Нет —
     * роутер принимает одометр в команде REFUEL. Поэтому:
     *   если задан одометр — шлём REFUEL(0 л, odo), он обновит одометр;
     *   бак ставим отдельной командой init.
     */
    /* ОДНА команда: бак + одометр. Раньше одометр шёл отдельным REFUEL
     * с is_full=false — роутер в этой ветке его не обрабатывал, мили
     * терялись, и на приборке оставался старый пробег. */
    esp_err_t err = udp_cmd_tank_init((float)s_init_l, s_init_odo);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "инициализация отправлена: бак %lu л, одометр %lu миль",
                 (unsigned long)s_init_l, (unsigned long)s_init_odo);
    } else {
        ESP_LOGW(TAG, "инициализация не отправлена: %s", esp_err_to_name(err));
    }
}

/* ========================================================================= */
/*  Сбросы                                                                   */
/* ========================================================================= */

/* Обновление прошивки: старт OTA из файла на карте. */
static void on_ota_start(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    /* Скорость — чтобы не шить на ходу. */
    hud_telemetry_t tel;
    int speed = 0;
    if (data_source_get(&tel) && tel.valid_speed) {
        speed = tel.speed_kmh;
    }

    esp_err_t err = ota_update_start(speed);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "OTA не запущено: %s", esp_err_to_name(err));
    } else {
        ESP_LOGW(TAG, "OTA запущено");
    }
    refresh();
}

/* Периодическое обновление индикатора прошивки (200 мс). */
static void ota_tick_cb(lv_timer_t *t)
{
    (void)t;
    ota_progress_t p;
    ota_update_get_progress(&p);

    if (s_bar_ota == NULL) {
        return;
    }

    if (p.state == OTA_IDLE || p.state == OTA_FAILED) {
        /* Ничего не идёт или ошибка — кнопка снова доступна (можно
         * повторить), полосу скрываем. При ошибке текст остаётся. */
        if (s_btn_ota && lv_obj_has_flag(s_btn_ota, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s_btn_ota, LV_OBJ_FLAG_HIDDEN);
        }
        if (!lv_obj_has_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);
        }
        if (p.state == OTA_FAILED && s_lbl_fw) {
            lv_label_set_text(s_lbl_fw, p.message);
            lv_obj_set_style_text_color(s_lbl_fw, lv_color_hex(C_WARN_FG), LV_PART_MAIN);
        }
        return;
    }

    /* Идёт или завершено — прячем кнопку, показываем полосу. */
    if (s_btn_ota) {
        lv_obj_add_flag(s_btn_ota, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_remove_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_bar_ota, p.percent, LV_ANIM_OFF);

    if (s_lbl_fw) {
        lv_label_set_text(s_lbl_fw, p.message);
        uint32_t col = (p.state == OTA_FAILED) ? C_WARN_FG : C_ACCENT;
        lv_obj_set_style_text_color(s_lbl_fw, lv_color_hex(col), LV_PART_MAIN);
    }
}

/* Сброс лога на карте: файл растёт постоянно, иногда надо начать заново. */
static void on_log_reset(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    esp_err_t err = logger_clear();
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "лог на карте сброшен");
    } else {
        ESP_LOGW(TAG, "лог не сброшен: %s", esp_err_to_name(err));
    }
    refresh();
}

/* Сброс текущей поездки: обнулить счётчики времени и начать заново.
 * Пробег и расход в роутере НЕ трогаются — они владельца, не наши. */
static void on_trip_reset(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    trip_reset();
    ESP_LOGW(TAG, "поездка сброшена вручную");
    refresh();
}

/* ========================================================================= */
/*  Создание экрана                                                          */
/* ========================================================================= */

lv_obj_t *settings_screen_create(void)
{
    if (s_scr != NULL) {
        return s_scr;
    }

    s_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_scr);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, LV_PART_MAIN);

    mk_label(s_scr, "НАСТРОЙКИ", 30, 12, &ui_font_BaseFont20, C_ACCENT);

    /* ================= ЛЕВАЯ КОЛОНКА ================= */

    /* ---- Громкость ---- */
    mk_label(s_scr, "ГРОМКОСТЬ", 30, 66, &ui_font_BaseFont16, C_TEXT);
    mk_button(s_scr, "-", 30, 94, 90, 60, C_KEY, C_ACCENT, on_vol_minus, NULL);
    s_lbl_vol = mk_label(s_scr, "25%", 140, 108, &ui_font_BaseFont20, C_ACCENT);
    lv_obj_set_width(s_lbl_vol, 120);
    lv_obj_set_style_text_align(s_lbl_vol, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    mk_button(s_scr, "+", 280, 94, 90, 60, C_KEY, C_ACCENT, on_vol_plus, NULL);

    /* ---- Резина ---- */
    mk_label(s_scr, "РЕЗИНА", 30, 178, &ui_font_BaseFont16, C_TEXT);

    s_dd_profile = lv_dropdown_create(s_scr);
    lv_obj_set_pos(s_dd_profile, 30, 206);
    lv_obj_set_size(s_dd_profile, 340, 54);
    lv_obj_set_style_text_font(s_dd_profile, &ui_font_BaseFont16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_dd_profile, lv_color_hex(C_FIELD), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_dd_profile, lv_color_hex(C_ACCENT), LV_PART_MAIN);
    lv_dropdown_set_symbol(s_dd_profile, "v");

    {
        lv_obj_t *list = lv_dropdown_get_list(s_dd_profile);
        if (list != NULL) {
            lv_obj_set_style_text_font(list, &ui_font_BaseFont16, LV_PART_MAIN);
            lv_obj_set_style_text_font(list, &ui_font_BaseFont16, LV_PART_SELECTED);
            lv_obj_set_style_bg_color(list, lv_color_hex(C_BG), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_text_color(list, lv_color_hex(0xDDDDDD), LV_PART_MAIN);
            lv_obj_set_style_text_color(list, lv_color_hex(0x00FF66), LV_PART_SELECTED);
            lv_obj_set_style_bg_color(list, lv_color_hex(0x0A3A4A), LV_PART_SELECTED);
        }
    }
    lv_obj_add_event_cb(s_dd_profile, on_profile_changed, LV_EVENT_VALUE_CHANGED, NULL);

    mk_label(s_scr, "HUD:", 30, 280, &ui_font_BaseFont16, C_TEXT);
    mk_field(s_scr, 100, 272, 150, 54, on_tap_tire_hud, NULL, &s_lbl_hud);
    mk_label(s_scr, "GPS:", 270, 280, &ui_font_BaseFont16, C_TEXT);
    mk_field(s_scr, 340, 272, 150, 54, on_tap_tire_gps, NULL, &s_lbl_gps);

    mk_button(s_scr, "ПРИМЕНИТЬ РЕЗИНУ", 30, 348, 460, 60,
              C_OK, C_OK_FG, on_tire_apply, NULL);

    /* ================= ПРАВАЯ КОЛОНКА ================= */

    /* ---- Ожидание чека ---- */
    mk_label(s_scr, "ОЖИДАНИЕ ЧЕКА", 530, 66, &ui_font_BaseFont16, C_TEXT);
    s_lbl_pend = mk_label(s_scr, "нет", 530, 96, &ui_font_BaseFont20, 0x556677);
    mk_button(s_scr, "СБРОСИТЬ ОЖИДАНИЕ", 530, 134, 460, 60,
              C_WARN, C_WARN_FG, on_pending_reset, NULL);

    /* ---- Инициализация ---- */
    mk_label(s_scr, "ИНИЦИАЛИЗАЦИЯ", 530, 222, &ui_font_BaseFont16, C_TEXT);

    mk_label(s_scr, "Литры:", 530, 262, &ui_font_BaseFont16, C_TEXT);
    mk_field(s_scr, 640, 254, 140, 54, on_tap_init_liters, NULL, &s_lbl_liters);

    mk_label(s_scr, "Одометр:", 530, 330, &ui_font_BaseFont16, C_TEXT);
    mk_field(s_scr, 640, 322, 180, 54, on_tap_init_odo, NULL, &s_lbl_odo);
    mk_label(s_scr, "миль", 830, 334, &ui_font_BaseFont16, C_TEXT);

    mk_button(s_scr, "ЗАПИСАТЬ В РОУТЕР", 530, 396, 460, 60,
              C_OK, C_OK_FG, on_init_apply, NULL);

    /* ================= СБРОСЫ (нижняя полоса) ================= */

    mk_label(s_scr, "ЛОГ", 30, 476, &ui_font_BaseFont16, C_TEXT);
    s_lbl_log = mk_label(s_scr, "—", 80, 476, &ui_font_BaseFont16, C_DIM);
    mk_button(s_scr, "СБРОСИТЬ ЛОГИ", 30, 502, 220, 58,
              C_WARN, C_WARN_FG, on_log_reset, NULL);

    mk_button(s_scr, "СБРОСИТЬ ПОЕЗДКУ", 280, 502, 230, 58,
              C_WARN, C_WARN_FG, on_trip_reset, NULL);

    /* ================= ПРОШИВКА (нижняя правая часть) ================= */

    mk_label(s_scr, "ПРОШИВКА", 530, 476, &ui_font_BaseFont16, C_TEXT);
    s_lbl_fw = mk_label(s_scr, "—", 630, 476, &ui_font_BaseFont16, C_DIM);

    s_btn_ota = mk_button(s_scr, "ОБНОВИТЬ ПРОШИВКУ", 530, 502, 460, 58,
                          C_OK, C_OK_FG, on_ota_start, NULL);

    /* Полоса прогресса — на месте кнопки, скрыта по умолчанию. */
    s_bar_ota = lv_bar_create(s_scr);
    lv_obj_set_pos(s_bar_ota, 530, 502);
    lv_obj_set_size(s_bar_ota, 460, 58);
    lv_obj_set_style_bg_color(s_bar_ota, lv_color_hex(C_FIELD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_bar_ota, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar_ota, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_bar_ota, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_bar_ota, 0, 100);
    lv_obj_add_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);

    /* Таймер прогресса прошивки. */
    lv_timer_create(ota_tick_cb, 200, NULL);

    /* ================= КЛАВИАТУРА (поверх, скрыта) ================= */

    s_kbd = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_kbd);
    lv_obj_remove_flag(s_kbd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_kbd, 1024, 600);
    lv_obj_set_pos(s_kbd, 0, 0);
    lv_obj_set_style_bg_color(s_kbd, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_kbd, LV_OPA_80, LV_PART_MAIN);

    lv_obj_t *pad = lv_obj_create(s_kbd);
    lv_obj_remove_style_all(pad);
    lv_obj_remove_flag(pad, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(pad, 520, 500);
    lv_obj_center(pad);
    lv_obj_set_style_bg_color(pad, lv_color_hex(0x0E1620), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pad, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(pad, 12, LV_PART_MAIN);
    lv_obj_set_style_border_width(pad, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(pad, lv_color_hex(C_ACCENT), LV_PART_MAIN);

    s_kbd_value = mk_label(pad, "0", 20, 14, &ui_font_BaseFont20, C_ACCENT);
    lv_obj_set_width(s_kbd_value, 480);
    lv_obj_set_style_text_align(s_kbd_value, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* 3 x 4 */
    const int kx0 = 20, ky0 = 60, kw = 152, kh = 76, gap = 12;
    struct { const char *t; int d; lv_event_cb_t cb; uint32_t bg, fg; } keys[12] = {
        { "1", 1, on_kbd_digit, C_KEY, C_ACCENT },
        { "2", 2, on_kbd_digit, C_KEY, C_ACCENT },
        { "3", 3, on_kbd_digit, C_KEY, C_ACCENT },
        { "4", 4, on_kbd_digit, C_KEY, C_ACCENT },
        { "5", 5, on_kbd_digit, C_KEY, C_ACCENT },
        { "6", 6, on_kbd_digit, C_KEY, C_ACCENT },
        { "7", 7, on_kbd_digit, C_KEY, C_ACCENT },
        { "8", 8, on_kbd_digit, C_KEY, C_ACCENT },
        { "9", 9, on_kbd_digit, C_KEY, C_ACCENT },
        { "C", 0, on_kbd_clear, C_WARN, C_WARN_FG },
        { "0", 0, on_kbd_digit, C_KEY, C_ACCENT },
        { "<", 0, on_kbd_backspace, C_WARN, C_WARN_FG },
    };

    for (int i = 0; i < 12; i++) {
        int col = i % 3;
        int row = i / 3;
        mk_button(pad, keys[i].t,
                  kx0 + col * (kw + gap), ky0 + row * (kh + gap),
                  kw, kh, keys[i].bg, keys[i].fg,
                  keys[i].cb, (void *)(intptr_t)keys[i].d);
    }

    mk_button(pad, "ОТМЕНА", 20, 428, 230, 56, C_WARN, C_WARN_FG, on_kbd_cancel, NULL);
    mk_button(pad, "ГОТОВО", 270, 428, 230, 56, C_OK, C_OK_FG, on_kbd_ok, NULL);

    lv_obj_add_flag(s_kbd, LV_OBJ_FLAG_HIDDEN);

    /* ---- Заполнение ---- */
    {
        int n = tires_count();
        char opts[TIRES_MAX * (TIRES_ALIAS_LEN + 1) + 8];
        opts[0] = 0;
        size_t pos = 0;
        for (int i = 0; i < n; i++) {
            const tire_profile_t *p = tires_get(i);
            if (p == NULL) break;
            int w = snprintf(opts + pos, sizeof(opts) - pos, "%s%s",
                             (i == 0) ? "" : "\n", p->alias);
            if (w <= 0) break;
            pos += (size_t)w;
            if (pos >= sizeof(opts) - 1) break;
        }
        lv_dropdown_set_options(s_dd_profile, opts);
        lv_dropdown_set_selected(s_dd_profile, 0);

        const tire_profile_t *p0 = tires_get(0);
        if (p0 != NULL) {
            s_tire_hud = p0->speed_hud;
            s_tire_gps = p0->speed_gps;
        }
    }

    refresh();
    ESP_LOGI(TAG, "экран настроек создан");
    return s_scr;
}

/* Обновлять при каждом показе экрана (статус ожидания мог измениться). */
void settings_screen_refresh(void)
{
    if (s_scr != NULL) {
        refresh();
    }
}
