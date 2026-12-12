/*
 * trip — учёт поездки и заезда. См. trip.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "trip.h"

#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "TRIP";

#define NVS_NS    "hud"
#define NVS_KEY   "trip"
#define SCHEMA_V  1

/* Порог «мотор работает» — как в drive_state (ENGINE_RPM_MIN = 650),
 * но здесь мы получаем готовый флаг engine, поэтому константа не нужна. */

/* ------------------------------------------------------------------------- */
/*  Состояние                                                                */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t  ver;

    /* --- Поездка (переживает перезагрузку) --- */
    uint32_t number;          /* сквозной номер поездки */
    uint32_t start_utc;       /* время старта (unix) */
    uint64_t start_fuel_ml;   /* счётчик топлива на старте */
    uint64_t start_dist_m;    /* счётчик пробега на старте */
    uint32_t max_speed;       /* макс скорость */
    uint32_t engine_sec;      /* мотор работал */
    uint32_t moving_sec;      /* ехали */
    uint32_t idle_sec;        /* стояли с мотором */
    uint32_t stops;           /* сколько раз глох */

    /* --- Текущий заезд --- */
    uint32_t drive_no;        /* номер заезда внутри поездки */
    uint32_t drive_start_utc;
    uint64_t drive_start_fuel_ml;
    uint64_t drive_start_dist_m;
    uint32_t drive_max_speed;
    uint32_t drive_engine_sec;
    uint32_t drive_moving_sec;
    uint32_t drive_idle_sec;

    /* --- Текущее состояние (не переживает перезагрузку) --- */
    bool     active;          /* поездка идёт */
    bool     engine;          /* мотор работал на прошлом тике */
    bool     in_drive;        /* заезд идёт */
    int32_t  off_sec;         /* секунд с остановки мотора */
} trip_state_t;

static trip_state_t s_st;
static SemaphoreHandle_t s_lock = NULL;
static int64_t s_last_save_us = 0;

/* Последние значения счётчиков от роутера. */
static uint64_t s_fuel_ml = 0;
static uint64_t s_dist_m  = 0;
static bool     s_counters_ok = false;

/* ------------------------------------------------------------------------- */
/*  NVS                                                                      */
/* ------------------------------------------------------------------------- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_blob(h, NVS_KEY, &s_st, sizeof(s_st)) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
    s_last_save_us = esp_timer_get_time();
}

static void load(void)
{
    memset(&s_st, 0, sizeof(s_st));
    s_st.ver = SCHEMA_V;

    nvs_handle_t h;
    size_t len = sizeof(s_st);
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        trip_state_t tmp;
        if (nvs_get_blob(h, NVS_KEY, &tmp, &len) == ESP_OK &&
            len == sizeof(tmp) && tmp.ver == SCHEMA_V) {
            s_st = tmp;

            /* После перезагрузки мотор мог быть заглушен — состояние
             * «двигались» не восстанавливаем, но поездку сохраняем. */
            s_st.engine = false;
            s_st.in_drive = false;
            s_st.off_sec = 0;

            ESP_LOGI(TAG, "состояние восстановлено: поездка #%lu, заезд %lu",
                     (unsigned long)s_st.number, (unsigned long)s_st.drive_no);
        }
        nvs_close(h);
    }

    if (s_st.number == 0) {
        s_st.number = 1;
    }
}

/* ------------------------------------------------------------------------- */
/*  Расчёты                                                                  */
/* ------------------------------------------------------------------------- */

static void fill_stats(trip_stats_t *o, bool for_drive)
{
    memset(o, 0, sizeof(*o));

    uint64_t start_fuel = for_drive ? s_st.drive_start_fuel_ml : s_st.start_fuel_ml;
    uint64_t start_dist = for_drive ? s_st.drive_start_dist_m  : s_st.start_dist_m;

    if (!s_counters_ok || s_fuel_ml < start_fuel || s_dist_m < start_dist) {
        return;   /* данные недостоверны — не показываем ерунду */
    }

    uint32_t fuel_ml = (uint32_t)(s_fuel_ml - start_fuel);
    uint32_t dist_m  = (uint32_t)(s_dist_m - start_dist);

    o->valid        = true;
    o->fuel_ml      = fuel_ml;
    o->distance_m   = dist_m;
    o->max_speed    = for_drive ? s_st.drive_max_speed : s_st.max_speed;
    o->engine_sec   = for_drive ? s_st.drive_engine_sec : s_st.engine_sec;
    o->moving_sec   = for_drive ? s_st.drive_moving_sec : s_st.moving_sec;
    o->idle_sec     = for_drive ? s_st.drive_idle_sec   : s_st.idle_sec;

    uint32_t start_utc = for_drive ? s_st.drive_start_utc : s_st.start_utc;
    uint32_t now_utc = (uint32_t)time(NULL);
    if (start_utc != 0 && now_utc > start_utc) {
        o->duration_sec = now_utc - start_utc;
    } else {
        o->duration_sec = o->engine_sec;
    }

    /* Средняя — по времени в движении, иначе стоянки занизят её. */
    if (o->moving_sec > 0) {
        o->avg_speed = ((float)dist_m / 1000.0f) /
                       ((float)o->moving_sec / 3600.0f);
    }

    /* л/100 км */
    if (dist_m > 100) {
        o->l100 = ((float)fuel_ml / 1000.0f) / ((float)dist_m / 100000.0f);
    }
}

/* ------------------------------------------------------------------------- */
/*  Тик                                                                      */
/* ------------------------------------------------------------------------- */

static void start_trip_locked(void)
{
    memset(&s_st.max_speed, 0, sizeof(s_st.max_speed));
    s_st.start_utc     = (uint32_t)time(NULL);
    s_st.start_fuel_ml = s_fuel_ml;
    s_st.start_dist_m  = s_dist_m;
    s_st.max_speed     = 0;
    s_st.engine_sec    = 0;
    s_st.moving_sec    = 0;
    s_st.idle_sec      = 0;
    s_st.stops         = 0;
    s_st.active        = true;

    s_st.drive_no = 0;

    ESP_LOGI(TAG, "ПОЕЗДКА #%lu начата (топливо=%llu мл, пробег=%llu м)",
             (unsigned long)s_st.number,
             (unsigned long long)s_fuel_ml,
             (unsigned long long)s_dist_m);
    save();
}

static void start_drive_locked(void)
{
    s_st.drive_no++;
    s_st.drive_start_utc     = (uint32_t)time(NULL);
    s_st.drive_start_fuel_ml = s_fuel_ml;
    s_st.drive_start_dist_m  = s_dist_m;
    s_st.drive_max_speed     = 0;
    s_st.drive_engine_sec    = 0;
    s_st.drive_moving_sec    = 0;
    s_st.drive_idle_sec      = 0;
    s_st.in_drive            = true;

    ESP_LOGI(TAG, "заезд %lu начат (поездка #%lu)",
             (unsigned long)s_st.drive_no, (unsigned long)s_st.number);
    save();
}

static void close_trip_locked(void)
{
    ESP_LOGI(TAG, "ПОЕЗДКА #%lu закрыта: мотор %.0f мин, ехали %.0f мин, "
                  "пробег %.1f км, топливо %.2f л",
             (unsigned long)s_st.number,
             (double)s_st.engine_sec / 60.0,
             (double)s_st.moving_sec / 60.0,
             (double)(s_dist_m - s_st.start_dist_m) / 1000.0,
             (double)(s_fuel_ml - s_st.start_fuel_ml) / 1000.0);

    s_st.active = false;
    s_st.in_drive = false;
    s_st.number++;        /* следующая поездка — новый номер */

    /* Точки старта обнуляем: при следующем старте возьмём актуальные. */
    s_st.start_fuel_ml = 0;
    s_st.start_dist_m  = 0;

    save();
}

void trip_tick(bool engine, int speed,
               uint64_t fuel_ml, uint64_t dist_m, bool counters_ok)
{
    if (s_lock == NULL) {
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return;
    }

    s_fuel_ml = fuel_ml;
    s_dist_m  = dist_m;
    s_counters_ok = counters_ok;

    bool need_save = false;

    if (engine) {
        /* Мотор работает. */
        if (!s_st.active) {
            start_trip_locked();
        }
        if (!s_st.in_drive) {
            start_drive_locked();
        }

        s_st.off_sec = 0;

        /* Накопление времени. */
        s_st.engine_sec++;
        s_st.drive_engine_sec++;
        if (speed > 3) {
            s_st.moving_sec++;
            s_st.drive_moving_sec++;
        } else {
            s_st.idle_sec++;
            s_st.drive_idle_sec++;
        }

        /* Максимумы. */
        if ((uint32_t)speed > s_st.max_speed) {
            s_st.max_speed = (uint32_t)speed;
        }
        if ((uint32_t)speed > s_st.drive_max_speed) {
            s_st.drive_max_speed = (uint32_t)speed;
        }

    } else {
        /* Мотор заглушен. */
        if (s_st.in_drive) {
            s_st.in_drive = false;
            s_st.stops++;
            ESP_LOGI(TAG, "заезд %lu завершён (поездка #%lu продолжается)",
                     (unsigned long)s_st.drive_no, (unsigned long)s_st.number);
            need_save = true;
        }

        if (s_st.active) {
            s_st.off_sec++;

            /* Мотор молчал 15 минут — поездка закончена. */
            if (s_st.off_sec >= TRIP_STOP_MINUTES * 60) {
                close_trip_locked();
                need_save = false;   /* close_trip уже сохранил */
            }
        }
    }

    s_st.engine = engine;

    /* Периодическое сохранение — чтобы перезагрузка не потеряла накопленное. */
    int64_t now = esp_timer_get_time();
    if (need_save || (s_st.active && (now - s_last_save_us) > TRIP_SAVE_PERIOD_MS * 1000LL)) {
        save();
    }

    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------------- */
/*  Публичные геттеры                                                        */
/* ------------------------------------------------------------------------- */

esp_err_t trip_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        load();
        xSemaphoreGive(s_lock);
    }

    ESP_LOGI(TAG, "учёт поездок готов (поездка #%lu, активна=%d)",
             (unsigned long)s_st.number, (int)s_st.active);
    return ESP_OK;
}

void trip_get_stats(trip_stats_t *out)
{
    if (out == NULL) return;
    if (s_lock == NULL || !s_st.active) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        fill_stats(out, false);
        xSemaphoreGive(s_lock);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

void trip_get_drive(trip_stats_t *out)
{
    if (out == NULL) return;
    if (s_lock == NULL || !s_st.in_drive) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        fill_stats(out, true);
        xSemaphoreGive(s_lock);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

bool trip_is_active(void)
{
    return s_st.active;
}

uint32_t trip_number(void)
{
    return s_st.number;
}

uint32_t trip_drive_number(void)
{
    return s_st.drive_no;
}

uint32_t trip_start_utc(void)
{
    return s_st.start_utc;
}

void trip_reset(void)
{
    if (s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        ESP_LOGW(TAG, "принудительный сброс поездки #%lu",
                 (unsigned long)s_st.number);
        s_st.active = false;
        s_st.in_drive = false;
        s_st.number++;
        save();
        xSemaphoreGive(s_lock);
    }
}
