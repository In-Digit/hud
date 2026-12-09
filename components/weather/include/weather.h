/*
 * weather — текущая погода по координатам, Open-Meteo.
 *
 * Зачем: расписание усталости зависит от обстановки. Осадки и гололёд
 * приходят явными кодами WMO, угадывать не надо.
 *
 * Сервис бесплатный и БЕЗ КЛЮЧА API — нечего хранить и нечему протухать.
 *
 * Ответ кэшируется в NVS: после перезагрузки погода не «пропадает»,
 * а живёт до следующего запроса (с отметкой времени).
 *
 * Запрос делает вызывающий код — компонент только ходит в сеть
 * и разбирает ответ. Переключением сетей он не занимается.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Коды WMO, которые нас интересуют. */
#define WMO_FREEZING_DRIZZLE_L 56
#define WMO_FREEZING_DRIZZLE_H 57
#define WMO_FREEZING_RAIN_L    66
#define WMO_FREEZING_RAIN_H    67

typedef struct {
    bool  valid;
    int   temp_c;        /* текущая */
    int   tmin_c;        /* минимум на сутки */
    int   tmax_c;        /* максимум на сутки */
    int   wind_ms;       /* ветер, м/с */
    int   code;          /* WMO */
    bool  precipitation; /* есть осадки */
    bool  ice;           /* гололёд */
    int64_t fetched_us;    /* аптайм, когда получено (для лога) */
    int64_t fetched_epoch; /* реальное время (UNIX), когда получено */
} weather_t;

void weather_init(void);

/**
 * Сходить за погодой. Требует уже поднятого соединения с интернетом.
 * При успехе обновляет кэш (в памяти и в NVS).
 */
esp_err_t weather_fetch(double lat, double lon);

/** Текущие данные (возможно, из кэша). */
const weather_t *weather_get(void);

/** Погода не старше max_age_sec? */
bool weather_fresh(uint32_t max_age_sec);

/**
 * Человеческая строка для метки: «−1…+1°, дождь со снегом, гололёд».
 * Коротко: в движении читать некогда.
 */
void weather_text(char *buf, size_t len);

#ifdef __cplusplus
}
#endif
