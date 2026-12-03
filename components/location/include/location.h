/*
 * location — где мы, без GPS.
 *
 * Пять точек по маршруту Ломоносов — Старая Русса. Положение определяется
 * пройденным расстоянием: маршрут известен, точки расставлены, значит
 * по километражу понятно, чья погода сейчас актуальна.
 *
 * Четыре режима, перебор по клику на иконку GPS:
 *   Ломоносов -> Старая Русса -> Ломоносов→Русса -> Русса→Ломоносов
 *
 * Режим переживает перезагрузку (NVS): выбрал «у тёщи» — так и останется,
 * пока сам не переключишь.
 *
 * АВТОЗАВЕРШЕНИЕ ПОЕЗДКИ: если стоим час с заглушенным мотором И уже
 * доехали до конечной точки маршрута — режим сам становится «этот город».
 * Обед в Луге на 45 минут этого не сделает: во-первых, меньше часа,
 * во-вторых, Луга — не конечная.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GPS_MODE_LOMONOSOV = 0,   /* фиксированная точка */
    GPS_MODE_RUSSA     = 1,   /* фиксированная точка */
    GPS_MODE_TO_RUSSA  = 2,   /* маршрут туда */
    GPS_MODE_TO_LOMO   = 3,   /* маршрут обратно */
    GPS_MODE_COUNT     = 4,
} gps_mode_t;

/* Индексы точек. */
enum {
    PT_LOMONOSOV = 0,
    PT_GATCHINA  = 1,
    PT_LUGA      = 2,
    PT_NOVGOROD  = 3,
    PT_RUSSA     = 4,
    PT_COUNT     = 5,
};

#define LOC_ROUTE_KM   330   /* полная длина маршрута */

void location_init(void);

gps_mode_t location_mode(void);
/** Перебрать режим по кругу и сохранить. Возвращает новый режим. */
gps_mode_t location_next_mode(void);

/** Это маршрут (поездка), а не фиксированная точка? */
bool location_is_route(void);

/** Текст режима для метки: «Ломоносов», «Ломоносов → Старая Русса». */
const char *location_mode_text(void);

/** Текущая точка (индекс), чья погода актуальна. */
int location_current_point(void);
const char *location_point_name(int idx);

double location_lat(void);
double location_lon(void);

/** Пройдено километров с момента выбора режима. */
uint32_t location_trip_km(void);

/**
 * Обновить по монотонному счётчику расстояния шлюза (метры).
 * Служит и для выбора точки, и для автозавершения поездки.
 */
void location_update(uint64_t total_distance_m, bool parked_long, bool engine_off);

#ifdef __cplusplus
}
#endif
