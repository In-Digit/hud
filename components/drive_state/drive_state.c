/*
 * drive_state — реализация. См. drive_state.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "drive_state.h"

#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "DRIVE";

/* Окно истории скорости для детектора пробки: 10 минут по 1 секунде. */
#define SPEED_HISTORY_LEN  600
#define EVAL_PERIOD_MS     3000     /* пересчёт режима раз в 3 сек */
#define BRAIN_TIMEOUT_MS   5000     /* мозг молчит дольше — берём свою логику */

typedef struct {
    uint8_t speed;
} speed_sample_t;

static speed_sample_t s_hist[SPEED_HISTORY_LEN];
static int            s_hist_idx   = 0;
static int            s_hist_count = 0;
static int64_t        s_last_sample_us = 0;

static bool     s_engine      = false;
static int      s_rpm         = 0;
static int      s_speed       = 0;
static int      s_temp        = 0;
static float    s_batt        = 0.0f;
static float    s_fuel        = 0.0f;

/* Аварии с гистерезисом. */
static bool s_alarm_temp = false;
static bool s_alarm_batt = false;
static bool s_alarm_fuel = false;

/* Режимы. */
static uint8_t s_mode       = 1;
static int64_t s_last_eval  = 0;

/* Мозг. */
static bool    s_brain_active  = false;
static uint8_t s_brain_mode    = 1;
static int64_t s_brain_last_us = 0;

/* Магистраль: 100+ удержание 120 сек (для звука 24). */
static int64_t s_hw_start_us = 0;
static bool    s_hw_active   = false;

/* ------------------------------------------------------------------------- */

void drive_state_init(void)
{
    memset(s_hist, 0, sizeof(s_hist));
    s_hist_idx = 0;
    s_hist_count = 0;
    s_engine = false;
    s_alarm_temp = s_alarm_batt = s_alarm_fuel = false;
    s_mode = 1;
    s_brain_active = false;
    s_hw_active = false;
    s_hw_start_us = 0;
    ESP_LOGI(TAG, "состояние движения инициализировано");
}

/* ------------------------------------------------------------------------- */
/*  История скорости                                                         */
/* ------------------------------------------------------------------------- */

static void history_push(uint8_t speed)
{
    int64_t now = esp_timer_get_time();
    /* Раз в секунду — одна запись. */
    if (s_last_sample_us != 0 && (now - s_last_sample_us) < 1000000) {
        return;
    }
    s_last_sample_us = now;

    s_hist[s_hist_idx].speed = speed;
    s_hist_idx = (s_hist_idx + 1) % SPEED_HISTORY_LEN;
    if (s_hist_count < SPEED_HISTORY_LEN) {
        s_hist_count++;
    }
}

static int history_max(void)
{
    int mx = 0;
    for (int i = 0; i < s_hist_count; i++) {
        if (s_hist[i].speed > mx) {
            mx = s_hist[i].speed;
        }
    }
    return mx;
}

/* ------------------------------------------------------------------------- */
/*  Обновление                                                               */
/* ------------------------------------------------------------------------- */

void drive_state_update(int rpm, int speed, int temp, float batt, float fuel)
{
    s_rpm   = rpm;
    s_speed = speed;
    s_temp  = temp;
    s_batt  = batt;
    s_fuel  = fuel;

    /* ---- Мотор ---- */
    bool was_engine = s_engine;
    s_engine = (rpm > ENGINE_RPM_MIN);

    if (was_engine != s_engine) {
        ESP_LOGI(TAG, "мотор: %s (rpm=%d)", s_engine ? "работает" : "заглушен", rpm);
        if (!s_engine) {
            /* Заглушили — сбрасываем всё, что зависит от работы. */
            s_alarm_temp = s_alarm_batt = s_alarm_fuel = false;
            s_hw_active = false;
            s_hw_start_us = 0;
            s_hist_count = 0;
            s_hist_idx = 0;
        }
    }

    /* ---- Магистраль: 100+ км/ч дольше 45 секунд ----
     *
     * ГИСТЕРЕЗИС ОБЯЗАТЕЛЕН. Раньше любое падение ниже 100 сбрасывало
     * таймер в ноль. А реальная скорость ВСЕГДА колеблется: эмулятор
     * даёт 98.5..101.5, на трассе машина тоже «дышит» на круизе. Итог —
     * 120 секунд никогда не набирались, индикатор не загорался.
     *
     * Теперь:
     *   вход   — 100 км/ч (начало отсчёта);
     *   выход  — ниже 95 км/ч (запас 5 км/ч на колебания);
     *   удержание — 45 секунд НЕПРЕРЫВНО в этой зоне.
     *
     * Почему 45, а не больше: на магистрали в РФ все едут 110-130,
     * ниже 90 никто не опускается. 45 секунд на такой скорости —
     * уже достаточный признак, что человек вышел на трассу.
     * Между 95 и 100 таймер продолжает идти: небольшие просадки не рвут. */
    if (s_engine) {
        int64_t now = esp_timer_get_time();
        const int HW_ENTER_KMH = 100;
        const int HW_EXIT_KMH  = 95;

        if (speed >= HW_ENTER_KMH) {
            /* Начало отсчёта (или продолжение — если уже идёт). */
            if (s_hw_start_us == 0) {
                s_hw_start_us = now;
                ESP_LOGI(TAG, "магистраль: отсчёт начат (speed=%d)", speed);
            }
        } else if (speed < HW_EXIT_KMH) {
            /* Уверенно упали ниже зоны — сбрасываем. */
            if (s_hw_start_us != 0) {
                ESP_LOGI(TAG, "магистраль: отсчёт сброшен (speed=%d)", speed);
            }
            s_hw_start_us = 0;
            s_hw_active = false;
        }
        /* Между 95 и 100 — ничего не меняем: таймер продолжает идти. */

        if (s_hw_start_us != 0) {
            int64_t held_sec = (now - s_hw_start_us) / 1000000LL;
            bool was_active = s_hw_active;
            s_hw_active = (held_sec >= 45);

            static int64_t s_last_log_us = 0;
            if (held_sec > 0 && held_sec % 30 == 0 &&
                (now - s_last_log_us) > 5LL * 1000000LL) {
                s_last_log_us = now;
                ESP_LOGI(TAG, "магистраль: держим %lld/%d сек (speed=%d)",
                         (long long)held_sec, 45, speed);
            }
            if (s_hw_active && !was_active) {
                ESP_LOGW(TAG, "МАГИСТРАЛЬ ВКЛ: 100+ км/ч уже %lld сек",
                         (long long)held_sec);
            }
        }

        history_push((uint8_t)(speed > 255 ? 255 : speed));
    }

    /* ---- Аварии с гистерезисом (только при работающем моторе) ---- */
    if (s_engine) {
        if (temp > ALARM_TEMP_IN)  s_alarm_temp = true;
        if (temp < ALARM_TEMP_OUT) s_alarm_temp = false;

        if (batt < ALARM_BATT_IN)  s_alarm_batt = true;
        if (batt > ALARM_BATT_OUT) s_alarm_batt = false;

        if (fuel < ALARM_FUEL_IN)  s_alarm_fuel = true;
        if (fuel > ALARM_FUEL_OUT) s_alarm_fuel = false;
    }

    /* ---- Режим: своя логика, только если мозга нет ---- */
    int64_t now = esp_timer_get_time();
    if (s_brain_active) {
        if ((now - s_brain_last_us) > BRAIN_TIMEOUT_MS * 1000LL) {
            s_brain_active = false;
            ESP_LOGW(TAG, "мозг молчит — перехожу на свою логику режимов");
        }
    }

    if (!s_brain_active && s_engine) {
        if ((now - s_last_eval) >= EVAL_PERIOD_MS * 1000LL) {
            s_last_eval = now;

            uint8_t candidate;
            /* ВАЖНО: нужно ПОЛНОЕ окно 10 минут (600 записей).
             * Раньше стояло 60 — это минута, отсюда преждевременная
             * «пробка» через минуту-полторы после старта. */
            if (s_hist_count >= SPEED_HISTORY_LEN) {
                /* Пробка: максимум за окно ниже 50. */
                int mx = history_max();
                if (mx < JAM_SPEED_MAX) {
                    candidate = 2;
                } else if (s_speed >= HIGHWAY_SPEED) {
                    candidate = 3;
                } else {
                    candidate = 1;
                }
            } else {
                /* Истории мало — по мгновенной скорости. */
                candidate = (s_speed >= HIGHWAY_SPEED) ? 3 : 1;
            }

            if (candidate != s_mode) {
                s_mode = candidate;
                ESP_LOGI(TAG, "режим: %s",
                         s_mode == 3 ? "трасса" : s_mode == 2 ? "пробка" : "город");
            }
        }
    }
}

void drive_state_set_brain_mode(uint8_t mode)
{
    if (mode < 1 || mode > 3) {
        return;
    }
    if (!s_brain_active) {
        ESP_LOGI(TAG, "мозг дал режим — своя логика отключается");
    }
    s_brain_active = true;
    s_brain_last_us = esp_timer_get_time();
    if (s_brain_mode != mode) {
        s_brain_mode = mode;
        s_mode = mode;
    }
}

bool drive_state_brain_active(void) { return s_brain_active; }
bool drive_state_engine_running(void) { return s_engine; }
int drive_state_rpm(void) { return s_rpm; }

bool drive_state_has_alarm(void)
{
    return s_engine && (s_alarm_temp || s_alarm_batt || s_alarm_fuel);
}

bool drive_state_alarm_temp(void) { return s_engine && s_alarm_temp; }
bool drive_state_alarm_batt(void) { return s_engine && s_alarm_batt; }
bool drive_state_alarm_fuel(void) { return s_engine && s_alarm_fuel; }

uint8_t drive_state_get_mode(void)
{
    return s_engine ? s_mode : 1;
}

bool drive_state_is_highway_speed(void)
{
    return s_engine && s_hw_active;
}

cat_state_t drive_state_get_cat(void)
{
    /* Мотор молчит — красный кот.
     * Сначала планировалось прятать кота совсем, но на практике выяснилось:
     * пустая зона выглядит как «экран мёртв». Красный кот честно говорит
     * «стоим, не едем». Звуки при этом всё равно молчат. */
    if (!s_engine) {
        return CAT_ALARM;
    }
    /* Авария перекрывает всё. */
    if (s_alarm_temp || s_alarm_batt || s_alarm_fuel) {
        return CAT_ALARM;
    }
    /* Дальше — режим. */
    if (s_mode == 3) return CAT_HIGHWAY;
    if (s_mode == 2) return CAT_CITY;
    return CAT_NORMAL;
}
