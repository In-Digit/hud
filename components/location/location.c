/*
 * location — реализация. См. location.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "location.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_timer.h"

static const char *TAG = "LOC";

#define NVS_NS    "hud"
#define NVS_KEY   "gps_mode"

typedef struct {
    const char *name;
    double lat;
    double lon;
    uint16_t dist_km;   /* от Ломоносова по маршруту */
} point_t;

static const point_t s_points[PT_COUNT] = {
    { "Ломоносов",    59.87, 29.75,   0 },
    { "Гатчина",      59.57, 30.13,  66 },
    { "Луга",         58.74, 29.85, 164 },
    { "Новгород",     58.52, 31.28, 218 },
    { "Старая Русса", 57.99, 31.36, 330 },
};

static gps_mode_t s_mode = GPS_MODE_LOMONOSOV;
static uint64_t   s_base_m = 0;
static bool       s_base_valid = false;
static uint32_t   s_trip_km = 0;

/* Для автозавершения: сколько секунд ПОДРЯД стоим заглушенными.
 * Считаем по реальному времени: таймер приборки тикает 10 раз в секунду. */
static int64_t s_parked_start_us = 0;
static int64_t s_last_upd_us = 0;

/* ------------------------------------------------------------------------- */

static void save_mode(gps_mode_t m)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, NVS_KEY, (uint8_t)m);
        nvs_commit(h);
        nvs_close(h);
    }
}

static gps_mode_t load_mode(void)
{
    nvs_handle_t h;
    uint8_t v = (uint8_t)GPS_MODE_LOMONOSOV;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, NVS_KEY, &v);
        nvs_close(h);
    }
    if (v >= GPS_MODE_COUNT) {
        v = GPS_MODE_LOMONOSOV;
    }
    return (gps_mode_t)v;
}

void location_init(void)
{
    s_mode = load_mode();
    s_base_valid = false;
    s_trip_km = 0;
    s_parked_start_us = 0;
    s_last_upd_us = 0;
    ESP_LOGI(TAG, "режим: %s", location_mode_text());
}

gps_mode_t location_mode(void) { return s_mode; }

bool location_is_route(void)
{
    return s_mode == GPS_MODE_TO_RUSSA || s_mode == GPS_MODE_TO_LOMO;
}

gps_mode_t location_next_mode(void)
{
    s_mode = (gps_mode_t)(((int)s_mode + 1) % GPS_MODE_COUNT);
    save_mode(s_mode);

    /* Новый режим — новый отсчёт километража. */
    s_base_valid = false;
    s_trip_km = 0;
    s_parked_start_us = 0;

    ESP_LOGI(TAG, "режим: %s", location_mode_text());
    return s_mode;
}

const char *location_mode_text(void)
{
    switch (s_mode) {
    case GPS_MODE_LOMONOSOV: return "Ломоносов";
    case GPS_MODE_RUSSA:     return "Старая Русса";
    case GPS_MODE_TO_RUSSA:  return "Ломоносов → Старая Русса";
    case GPS_MODE_TO_LOMO:   return "Старая Русса → Ломоносов";
    default:                 return "?";
    }
}

const char *location_point_name(int idx)
{
    if (idx < 0 || idx >= PT_COUNT) {
        return "?";
    }
    return s_points[idx].name;
}

/* Расстояние точки от начала текущего направления. */
static int point_dist_from_start(int idx)
{
    int d = s_points[idx].dist_km;
    if (s_mode == GPS_MODE_TO_LOMO) {
        d = LOC_ROUTE_KM - d;
    }
    return d;
}

int location_current_point(void)
{
    if (s_mode == GPS_MODE_LOMONOSOV) {
        return PT_LOMONOSOV;
    }
    if (s_mode == GPS_MODE_RUSSA) {
        return PT_RUSSA;
    }

    /* Маршрут: ближайшая точка по пройденному километражу. */
    int best = PT_LOMONOSOV;
    int best_delta = 0x7FFFFFFF;
    for (int i = 0; i < PT_COUNT; i++) {
        int d = point_dist_from_start(i);
        int delta = (int)s_trip_km - d;
        if (delta < 0) delta = -delta;
        if (delta < best_delta) {
            best_delta = delta;
            best = i;
        }
    }
    return best;
}

double location_lat(void) { return s_points[location_current_point()].lat; }
double location_lon(void) { return s_points[location_current_point()].lon; }

uint32_t location_trip_km(void) { return s_trip_km; }

void location_update(uint64_t total_distance_m, bool parked_long, bool engine_off)
{
    /* База километража — при первом вызове после выбора режима. */
    if (!s_base_valid) {
        s_base_m = total_distance_m;
        s_base_valid = true;
    }

    uint64_t delta_m = (total_distance_m >= s_base_m) ? (total_distance_m - s_base_m) : 0;
    uint32_t km = (uint32_t)(delta_m / 1000ULL);
    if (km > 2000) {
        km = 2000;   /* защита от мусора в счётчике */
    }
    s_trip_km = km;

    if (!location_is_route()) {
        s_parked_start_us = 0;
        return;
    }

    /* ---- Автозавершение поездки ----
     * Час с заглушенным мотором И уже в зоне конечной точки.
     */
    int64_t now_us = esp_timer_get_time();

    if (engine_off) {
        if (s_parked_start_us == 0) {
            s_parked_start_us = now_us;
        }
    } else {
        s_parked_start_us = 0;
    }

    if (s_parked_start_us != 0) {
        int64_t parked_us = now_us - s_parked_start_us;
        if (parked_us >= 3600LL * 1000000LL) {
            int dest = (s_mode == GPS_MODE_TO_RUSSA) ? PT_RUSSA : PT_LOMONOSOV;
            if (location_current_point() == dest) {
                gps_mode_t new_mode = (s_mode == GPS_MODE_TO_RUSSA)
                                      ? GPS_MODE_RUSSA : GPS_MODE_LOMONOSOV;
                ESP_LOGI(TAG, "поездка завершена (час на стоянке в точке назначения) — режим: %s",
                         s_points[dest].name);
                s_mode = new_mode;
                save_mode(new_mode);
                s_parked_start_us = 0;
                s_base_valid = false;
            }
        }
    }
    (void)parked_long;
}
