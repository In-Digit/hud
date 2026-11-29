/*
 * hud_view — адаптер: телеметрия → сеттеры приборки.
 *
 * Единственное место, где данные встречаются с отрисовкой. Приборка
 * (ui_mainScreen.c) не знает, откуда пришли числа, а источник данных
 * не знает, как они выглядят. Здесь они соединяются.
 *
 * Правило: сеттер вызывается ТОЛЬКО если данные валидны. Где данных нет —
 * на экране остаётся то, что нарисовано по умолчанию, а не выдуманный ноль.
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

static bool s_inited = false;
static bool s_time_valid = false;

/* Цвета из ui_mainScreen.h */
#define COL_CYAN   0x00FFFF
#define COL_RED    0xFF3333
#define COL_GREEN  0x00FF00
#define COL_ORANGE 0xFF7800

void hud_view_init(void)
{
    if (s_inited) {
        return;
    }
    ui_mainScreen_screen_init();

    /* ВАЖНО: screen_init() только СОЗДАЁТ объект экрана, но не грузит его.
     * В дашборде загрузку делал вызывающий код. Без этого виден дефолтный
     * пустой экран LVGL — белый. */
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

void hud_view_update(const hud_telemetry_t *tel)
{
    if (!s_inited || tel == NULL) {
        return;
    }

    char buf[64];

    /* ---- Стрелки: только по валидным данным ---- */
    if (tel->valid_speed) {
        fiona_set_speed(tel->speed_kmh);
    }
    if (tel->valid_rpm) {
        fiona_set_rpm(tel->rpm);
    }
    if (tel->valid_coolant) {
        fiona_set_coolant_temp(tel->coolant_c);
    }

    /* ---- Расход ---- */
    if (tel->valid_fuel_rate) {
        /* Сеттер ждёт л/ч × 10, ограничено 30 */
        uint8_t rate = (uint8_t)(tel->fuel_rate_lph * 10.0f);
        if (rate > 30) rate = 30;
        fiona_set_instant_fuel(rate);

        uint8_t l100 = 0;
        if (tel->valid_fuel_l100_window) {
            l100 = (uint8_t)(tel->fuel_l100_window + 0.5f);
            if (l100 > 99) l100 = 99;
        }
        fiona_set_instant_fuel_text((uint8_t)tel->fuel_rate_lph, l100);
    }

    /* ---- Топливо в баке (поток мозга) ---- */
    if (tel->valid_fuel_level) {
        uint16_t liters = (uint16_t)(tel->fuel_liters + 0.5f);
        fiona_set_fuel_level(liters);
    }

    /* ---- Одометр (поток мозга) ---- */
    if (tel->valid_odo_km) {
        snprintf(buf, sizeof(buf), "%lu км", (unsigned long)tel->odo_km);
        fiona_set_odo_text(buf);
    }

    /* ---- Время: от системных часов (поставлены из RTC/NTP) ----
     * Если время недостоверно — честный прочерк, а не правдоподобная ложь.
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

    /* ---- Индикаторы связи ---- */
    bool engine = (tel->flags & HUD_FLAG_ENGINE_RUNNING) != 0;
    fiona_set_image_esp(engine);

    /* Мозг присутствует, если пришли его поля. */
    bool brain_seen = tel->valid_fuel_level || tel->valid_odo_km;
    fiona_set_image_wifi(brain_seen);

    /* ---- Инфо-панели ---- */
    if (tel->valid_range_km) {
        snprintf(buf, sizeof(buf), "Запас %u км", (unsigned)tel->range_km);
        fiona_set_info_left(buf);
    }
    if (tel->valid_drive_mode) {
        static const char *modes[] = { "Город", "Трасса", "Спорт", "Эконом" };
        uint8_t m = tel->drive_mode & 3;
        snprintf(buf, sizeof(buf), "%s", modes[m]);
        fiona_set_info_right(buf);
    }
}
