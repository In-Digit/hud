/*
 * hud_view — реализация. См. hud_view.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "hud_view.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "esp_log.h"
#include "lvgl.h"

#include "ui_mainScreen.h"
#include "gui_assets.h"

static const char *TAG = "VIEW";

static bool s_inited    = false;

/* ---- Зона в центре: одиночный клик и двойной тап ---- */
#define ZONE_X        450
#define ZONE_Y        260
#define ZONE_W        140
#define ZONE_H        90
#define DOUBLE_TAP_MS 400

static lv_obj_t *s_zone          = NULL;
static lv_obj_t *s_lbl_indication = NULL;
static void (*s_cb_gps)(void)    = NULL;
static lv_timer_t *s_click_timer = NULL;
static void (*s_cb_single)(void) = NULL;
static void (*s_cb_double)(void) = NULL;

static void zone_click_cb(lv_event_t *e);
static void gps_click_cb(lv_event_t *e);
static void wifi_click_cb(lv_event_t *e);
static void (*s_cb_wifi)(void) = NULL;
static bool s_time_valid = false;

/* Верхний левый индикатор: связь с домашней сетью / интернетом / мозгом.
 * Нижний левый (сеть машины) управляется отдельно, в hud_view_tick_stale. */
static bool s_link_external = false;

/* Мигание индикатора «нет данных»: 1 Гц. */
#define BLINK_PERIOD_MS  500

static uint32_t s_blink_acc_ms = 0;
static bool     s_blink_state  = false;

void hud_view_init(void)
{
    if (s_inited) {
        return;
    }
    ui_mainScreen_screen_init();

    /* ВАЖНО: screen_init() только СОЗДАЁТ объект экрана, но не грузит его.
     * Без этого виден дефолтный пустой экран LVGL — белый.
     */
    if (ui_mainScreen != NULL) {
        lv_screen_load(ui_mainScreen);
        ESP_LOGI(TAG, "экран загружен");
    } else {
        ESP_LOGE(TAG, "ui_mainScreen == NULL!");
    }

    /* ---- Зона в центре: коты/стрелки и переключение режимов ----
     * Отдельный прозрачный объект: коты скрываются (мотор заглушен),
     * а зона должна оставаться кликабельной всегда.
     */
    /* На верхнем слое: зона должна работать и на полном, и на
     * облегчённом экране — они переключаются, а зона остаётся. */
    s_zone = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_zone);
    lv_obj_set_size(s_zone, ZONE_W, ZONE_H);
    lv_obj_set_pos(s_zone, ZONE_X, ZONE_Y);
    lv_obj_add_flag(s_zone, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_zone, zone_click_cb, LV_EVENT_CLICKED, NULL);
    /* Поднять над котами, чтобы клики доходили. */
    lv_obj_move_foreground(s_zone);

    /* ---- Строка индикации: под расходом, зелёная, без прокрутки ----
     * Ширина по содержимому, текст по центру. Сюда идёт город/маршрут
     * вперемешку с погодой.
     */
    s_lbl_indication = lv_label_create(ui_mainScreen);
    lv_obj_set_width(s_lbl_indication, LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(s_lbl_indication, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_lbl_indication, lv_color_hex(0x00FF00), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_lbl_indication, &ui_font_BaseFont, LV_PART_MAIN);
    lv_label_set_text(s_lbl_indication, " ");
    lv_obj_align(s_lbl_indication, LV_ALIGN_TOP_MID, 0, 92);

    /* Иконка GPS: клик перебирает режимы. Зажигается только на маршруте. */
    if (ui_ImageGPS != NULL) {
        lv_obj_add_flag(ui_ImageGPS, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(ui_ImageGPS, gps_click_cb, LV_EVENT_CLICKED, NULL);
    }
    if (ui_ImageWiFi != NULL) {
        lv_obj_add_event_cb(ui_ImageWiFi, wifi_click_cb, LV_EVENT_CLICKED, NULL);
    }

    s_inited = true;
    ESP_LOGI(TAG, "приборка создана, зона %dx%d на (%d,%d)", ZONE_W, ZONE_H, ZONE_X, ZONE_Y);
}

void hud_view_set_cat_visible(bool visible)
{
    if (!s_inited) {
        return;
    }
    fiona_set_image_cat(visible);
}

/* Сработал одиночный клик (после таймаута ожидания второго). */
static void single_click_timer_cb(lv_timer_t *t)
{
    lv_timer_delete(t);
    s_click_timer = NULL;
    if (s_cb_single) {
        s_cb_single();
    }
}

static void zone_click_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    /* Двойной тап: второй клик пришёл, пока тикал таймер ожидания. */
    if (s_click_timer != NULL) {
        lv_timer_delete(s_click_timer);
        s_click_timer = NULL;
        if (s_cb_double) {
            s_cb_double();
        }
        return;
    }

    /* Первый клик: ждём DOUBLE_TAP_MS, не придёт ли второй. */
    s_click_timer = lv_timer_create(single_click_timer_cb, DOUBLE_TAP_MS, NULL);
}

void hud_view_set_zone_cbs(void (*on_single)(void), void (*on_double)(void))
{
    s_cb_single = on_single;
    s_cb_double = on_double;
}

void hud_view_set_indication(const char *text, uint32_t color)
{
    if (!s_inited || s_lbl_indication == NULL) {
        return;
    }
    lv_label_set_text(s_lbl_indication, (text && text[0]) ? text : " ");
    lv_obj_set_style_text_color(s_lbl_indication, lv_color_hex(color), LV_PART_MAIN);
}

void hud_view_set_gps_active(bool active)
{
    if (!s_inited) {
        return;
    }
    fiona_set_image_gps(active);
}

static void gps_click_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_cb_gps) {
        s_cb_gps();
    }
}

void hud_view_set_gps_click_cb(void (*cb)(void))
{
    s_cb_gps = cb;
}

static void wifi_click_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_cb_wifi) {
        s_cb_wifi();
    }
}

void hud_view_set_wifi_click_cb(void (*cb)(void))
{
    s_cb_wifi = cb;
}

void hud_view_set_range(int km, bool valid)
{
    if (!s_inited) {
        return;
    }
    char buf[32];
    if (valid) {
        snprintf(buf, sizeof(buf), "%d км", km);
    } else {
        snprintf(buf, sizeof(buf), "-- км");
    }
    /* Правая нижняя метка: в дашборде там был суточный пробег,
     * здесь — запас хода на остатке бака. */
    fiona_set_day_odo_text(buf);
}

void hud_view_set_cat_mode(uint8_t mode)
{
    if (!s_inited) {
        return;
    }
    fiona_set_cat_mode(mode);
}

void hud_view_set_external_link(bool linked)
{
    s_link_external = linked;
}

void hud_view_set_time_valid(bool valid)
{
    s_time_valid = valid;
}

void hud_view_set_status(const char *text, uint32_t color)
{
    if (!s_inited) {
        return;
    }
    fiona_set_status_down(text);
    fiona_set_status_down_color(color);
}

void hud_view_tick_stale(bool car_net_ok, bool data_stale)
{
    if (!s_inited) {
        return;
    }

    /* УСТАРЕЛО: нижний индикатор теперь отдан мозгу (hud_view_tick_brain).
     * Здесь оставляем прошлую логику ТОЛЬКО как запасной вариант,
     * чтобы не сломать старый вид, если мозг ещё не вызывал tick_brain. */
    if (!car_net_ok) {
        fiona_set_image_esp(false);
        s_blink_acc_ms = 0;
        s_blink_state  = false;
        return;
    }

    if (!data_stale) {
        fiona_set_image_esp(true);
        s_blink_acc_ms = 0;
        s_blink_state  = false;
        return;
    }

    s_blink_acc_ms += 100;
    if (s_blink_acc_ms >= BLINK_PERIOD_MS) {
        s_blink_acc_ms = 0;
        s_blink_state = !s_blink_state;
    }
    fiona_set_image_esp(s_blink_state);
}

void hud_view_tick_brain(bool brain_seen, uint32_t brain_age_ms)
{
    if (!s_inited) {
        return;
    }

    /* Не видели мозг вообще — индикатор не горит. */
    if (!brain_seen || brain_age_ms == 0 || brain_age_ms == 0xFFFFFFFF) {
        fiona_set_image_esp(false);
        s_blink_acc_ms = 0;
        s_blink_state  = false;
        return;
    }

    /* Данные мозга свежие (< 3 сек) — горит ровно. */
    if (brain_age_ms < 3000) {
        fiona_set_image_esp(true);
        s_blink_acc_ms = 0;
        s_blink_state  = false;
        return;
    }

    /* Мозг был, но пропал — мигаем. */
    s_blink_acc_ms += 100;
    if (s_blink_acc_ms >= BLINK_PERIOD_MS) {
        s_blink_acc_ms = 0;
        s_blink_state = !s_blink_state;
    }
    fiona_set_image_esp(s_blink_state);
}

void hud_view_update(const hud_state_t *st)
{
    if (!s_inited) {
        return;
    }

    char buf[64];

    /* ---- Время: обновляется ВСЕГДА, состояние может быть NULL ----
     * Часы не зависят от данных шлюза.
     */
    if (s_time_valid) {
        time_t now = time(NULL);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        /* Формат ДД:ММ:ГГ-ЧЧ:ММ:СС (год = 2 цифры). */
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d-%02d:%02d:%02d",
                 tm_now.tm_mday, tm_now.tm_mon + 1, tm_now.tm_year % 100,
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    } else {
        snprintf(buf, sizeof(buf), "--:--:--");
    }
    fiona_set_time_digit(buf);

    if (st == NULL) {
        return;
    }

    /* ---- Стрелки: только по валидным данным ---- */
    if (st->validSpeed) {
        fiona_set_speed((uint16_t)st->speedValue);
        fiona_set_speed_digit_color(hud_color_speed(st));
    }
    if (st->validRpm) {
        fiona_set_rpm((uint16_t)st->rpmValue);
        fiona_set_rpm_digit_color(hud_color_rpm(st));
    }
    if (st->validTemp) {
        fiona_set_coolant_temp((int16_t)st->tempValue);
        fiona_set_coolant_temp_digit_color(hud_color_temp(st));
    }

    /* ---- Расход ----
     * Масштабы у сеттеров РАЗНЫЕ, и их легко перепутать (я перепутал):
     *   fiona_set_instant_fuel(uint8_t)      — л/ч ЦЕЛИКОМ (0..30);
     *   fiona_set_instant_fuel_text(uint8_t) — л/ч × 10 (внутри /10.0f).
     * Именно так это вызывал дашборд.
     */
    /* л/ч и л/100 обновляются РАЗДЕЛЬНО, каждый по своему флагу.
     * Раньше л/100 жил внутри validLph — если треба л/ч была невалидна,
     * л/100 вообще не рисовался. */
    if (st->validLph) {
        uint8_t lph_int = (uint8_t)(st->lphValue + 0.5f);
        if (lph_int > 30) lph_int = 30;
        fiona_set_instant_fuel(lph_int);
        fiona_set_instant_fuel_digit_color(hud_color_lph(st));
    }

    {
        uint8_t lph_x10 = (uint8_t)(st->lphValue * 10.0f + 0.5f);
        uint8_t l100 = 0;
        if (st->validL100) {
            l100 = (uint8_t)(st->l100kmValue + 0.5f);
            if (l100 > 99) l100 = 99;
        }
        fiona_set_instant_fuel_text(lph_x10, l100);
    }

    /* ---- Топливо (поток мозга) ---- */
    if (st->validFuel) {
        fiona_set_fuel_level((uint16_t)(st->fuelValue + 0.5f));
    }

    /* ---- Одометр (поток мозга) ---- */
    if (st->validOdo) {
        snprintf(buf, sizeof(buf), "%lu км", (unsigned long)st->odoKm);
        fiona_set_odo_text(buf);
    }

    /* ---- Индикаторы связи ----
     * Верхний левый (wifi)  — есть связь с домашней сетью / интернетом / мозгом.
     * Нижний левый (esp)   — есть связь с сетью машины (Fiona-net);
     *                        мигает, когда данных нет.
     * Нижним управляет hud_view_tick_stale(), здесь не трогаем.
     */
    fiona_set_image_wifi(s_link_external);

    /* ---- Инфо-панели: у каждого значения СВОЯ строка ----
     * Строка 0 слева  — запас хода
     * Строка 1 слева  — уровень шума
     * Строка 2 слева  — калибровка идёт
     * Остальные — резерв, добавляются по мере появления. */
    if (st->validRange) {
        snprintf(buf, sizeof(buf), "Запас %d км", st->rangeValue);
        fiona_set_info_left_line(0, buf);
    } else {
        fiona_set_info_left_line(0, "");
    }

    if (st->validDriveMode) {
        static const char *modes[] = { "Город", "Трасса", "Спорт", "Эконом" };
        snprintf(buf, sizeof(buf), "%s", modes[st->driveMode & 3]);
        fiona_set_info_right_line(0, buf);
    } else {
        fiona_set_info_right_line(0, "");
    }
}
