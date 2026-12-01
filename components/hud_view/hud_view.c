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

static const char *TAG = "VIEW";

static bool s_inited    = false;
static bool s_time_valid = false;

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

    s_inited = true;
    ESP_LOGI(TAG, "приборка создана");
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

void hud_view_tick_stale(bool data_stale)
{
    if (!s_inited) {
        return;
    }

    if (!data_stale) {
        /* Данные есть — индикатор скрыт, счётчик сброшен. */
        fiona_set_image_esp(false);
        s_blink_acc_ms = 0;
        s_blink_state  = false;
        return;
    }

    /* Данных нет — мигаем. Видно и днём, и ночью, и боковым зрением. */
    s_blink_acc_ms += 100;   /* шаг таймера */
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
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d",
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

    /* ---- Расход ---- */
    if (st->validLph) {
        uint8_t rate = (uint8_t)(st->lphValue * 10.0f);
        if (rate > 30) rate = 30;
        fiona_set_instant_fuel(rate);

        uint8_t l100 = 0;
        if (st->validL100) {
            l100 = (uint8_t)(st->l100kmValue + 0.5f);
            if (l100 > 99) l100 = 99;
        }
        fiona_set_instant_fuel_text((uint8_t)st->lphValue, l100);
        fiona_set_instant_fuel_digit_color(hud_color_lph(st));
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
     * Иконка ESP управляется hud_view_tick_stale() — она про свежесть данных.
     * Здесь только «мозг на связи».
     */
    fiona_set_image_wifi(st->validFuel || st->validOdo);

    /* ---- Инфо-панели ---- */
    if (st->validRange) {
        snprintf(buf, sizeof(buf), "Запас %d км", st->rangeValue);
        fiona_set_info_left(buf);
    }
    if (st->validDriveMode) {
        static const char *modes[] = { "Город", "Трасса", "Спорт", "Эконом" };
        snprintf(buf, sizeof(buf), "%s", modes[st->driveMode & 3]);
        fiona_set_info_right(buf);
    }
}
