/*
 * fuel_anchor — реализация. См. fuel_anchor.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "fuel_anchor.h"

#include <string.h>
#include <math.h>
#include <time.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "FUEL";

#define NVS_NAMESPACE  "hud"
#define NVS_KEY        "anchor"

static fuel_anchor_t s_anchor;
static float         s_liters = 0.0f;
static uint32_t      s_odo_km = 0;
static bool          s_have_current = false;

/* Последние известные счётчики шлюза (обновляются при каждом пакете,
 * даже если якоря нет). Нужны, чтобы при установке якоря запомнить
 * базовую линию, от которой считать дельту. */
static uint64_t      s_last_consumed_ml = 0;
static uint64_t      s_last_distance_m  = 0;
static bool          s_counters_seen    = false;

/* Якорь поставлен, но счётчиков шлюза ещё не видели.
 * Тогда при первом пакете просто запоминаем базовую линию,
 * НЕ вычитая топливо — иначе бак мгновенно уйдёт в ноль. */
static bool          s_baseline_pending = false;

/* ------------------------------------------------------------------------- */
/*  NVS                                                                      */
/* ------------------------------------------------------------------------- */

static esp_err_t save_to_nvs(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_blob(h, NVS_KEY, &s_anchor, sizeof(s_anchor));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "якорь сохранён: %.1f л, %lu км", s_anchor.liters,
                 (unsigned long)s_anchor.odo_km);
    } else {
        ESP_LOGW(TAG, "не удалось сохранить якорь: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t fuel_anchor_init(void)
{
    memset(&s_anchor, 0, sizeof(s_anchor));

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "якоря в NVS нет — ждём первых счётчиков");
        return err;
    }

    size_t len = sizeof(s_anchor);
    err = nvs_get_blob(h, NVS_KEY, &s_anchor, &len);
    nvs_close(h);

    if (err != ESP_OK || len != sizeof(s_anchor)) {
        memset(&s_anchor, 0, sizeof(s_anchor));
        ESP_LOGI(TAG, "якорь не прочитан (%s)", esp_err_to_name(err));
        return ESP_ERR_NOT_FOUND;
    }

    s_liters = s_anchor.liters;
    s_odo_km = s_anchor.odo_km;
    s_have_current = true;

    ESP_LOGI(TAG, "якорь из NVS: %.1f л, %lu км, сожжено %llu мл, пройдено %llu м",
             s_anchor.liters, (unsigned long)s_anchor.odo_km,
             (unsigned long long)s_anchor.consumed_ml,
             (unsigned long long)s_anchor.distance_m);
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/*  Пересчёт                                                                 */
/* ------------------------------------------------------------------------- */

void fuel_anchor_update(uint64_t consumed_ml, uint64_t distance_m)
{
    /* Запоминаем последние счётчики всегда. */
    s_last_consumed_ml = consumed_ml;
    s_last_distance_m  = distance_m;
    s_counters_seen    = true;

    /* Якорь поставлен без знания счётчиков (например, дома без сети):
     * первый пакет задаёт базовую линию, топливо не трогаем. */
    if (s_baseline_pending) {
        s_anchor.consumed_ml = consumed_ml;
        s_anchor.distance_m  = distance_m;
        s_baseline_pending   = false;
        ESP_LOGI(TAG, "базовая линия счётчиков: сожжено %llu мл, пройдено %llu м",
                 (unsigned long long)consumed_ml, (unsigned long long)distance_m);
        return;
    }

    if (!s_anchor.valid) {
        /* Нет настоящего якоря: берём текущие счётчики как ВРЕМЕННЫЙ.
         * Тогда видно, сколько сожжено с этого момента, хотя абсолютного
         * уровня топлива нет (показываем 0, экран решит что показать).
         */
        s_anchor.valid      = false;
        s_anchor.liters     = 0.0f;
        s_anchor.odo_km     = 0;
        s_anchor.consumed_ml = consumed_ml;
        s_anchor.distance_m  = distance_m;
        s_anchor.set_time    = 0;
        s_have_current = false;
        return;
    }

    /* Защита от сброса счётчиков шлюза (перепрошивка, стёртая NVS).
     * Отрицательная дельта = счётчик сбросился, не верим. */
    int64_t d_ml = (int64_t)consumed_ml - (int64_t)s_anchor.consumed_ml;
    int64_t d_m  = (int64_t)distance_m - (int64_t)s_anchor.distance_m;

    if (d_ml < 0) {
        ESP_LOGW(TAG, "счётчик топлива откатился (%lld) — переставляю якорь",
                 (long long)d_ml);
        s_anchor.consumed_ml = consumed_ml;
        d_ml = 0;
    }
    if (d_m < 0) {
        ESP_LOGW(TAG, "счётчик пробега откатился (%lld) — переставляю якорь",
                 (long long)d_m);
        s_anchor.distance_m = distance_m;
        d_m = 0;
    }

    float used_l = (float)d_ml / 1000.0f;
    s_liters = s_anchor.liters - used_l;
    if (s_liters < 0.0f) {
        s_liters = 0.0f;   /* ниже нуля не бывает, но защита нужна */
    }

    s_odo_km = s_anchor.odo_km + (uint32_t)(d_m / 1000);
    s_have_current = true;
}

/* ------------------------------------------------------------------------- */
/*  Установка якоря                                                          */
/* ------------------------------------------------------------------------- */

esp_err_t fuel_anchor_refuel(float liters_added)
{
    if (liters_added <= 0.0f) {
        ESP_LOGW(TAG, "заправка: неверное количество %.1f", liters_added);
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_anchor.valid) {
        /* Якоря нет — заправка создаёт его от нуля.
         * Счётчики берём текущие (они уже сохранены в update). */
        ESP_LOGW(TAG, "заправка без якоря: создаю якорь от текущего момента");
        s_anchor.liters = liters_added;
        s_anchor.odo_km = 0;
        s_anchor.valid  = true;
    } else {
        s_anchor.liters += liters_added;
        /* Одометр НЕ трогаем: он считается от старого якоря. */
    }

    s_anchor.set_time = (uint32_t)time(NULL);
    s_liters = s_anchor.liters;
    s_have_current = true;   /* БЕЗ ЭТОГО get_* всегда возвращал false */

    /* Базовая линия счётчиков: если данные уже были — берём последние,
     * иначе ждём первый пакет (иначе бак уйдёт в ноль). */
    if (s_counters_seen) {
        s_anchor.consumed_ml = s_last_consumed_ml;
        s_anchor.distance_m  = s_last_distance_m;
        s_baseline_pending   = false;
    } else {
        s_baseline_pending   = true;
    }

    ESP_LOGI(TAG, "заправка +%.1f л -> в баке %.1f л", liters_added, s_anchor.liters);
    return save_to_nvs();
}

esp_err_t fuel_anchor_set(float liters_in_tank, float odo_miles)
{
    if (liters_in_tank < 0.0f || odo_miles < 0.0f) {
        return ESP_ERR_INVALID_ARG;
    }

    s_anchor.liters  = liters_in_tank;
    s_anchor.odo_km  = (uint32_t)(odo_miles * MILES_TO_KM + 0.5f);
    s_anchor.valid   = true;
    s_anchor.set_time = (uint32_t)time(NULL);

    s_liters = s_anchor.liters;
    s_odo_km = s_anchor.odo_km;
    s_have_current = true;   /* БЕЗ ЭТОГО get_* всегда возвращал false */

    /* Базовая линия счётчиков: если данные уже были — берём последние,
     * иначе ждём первый пакет. */
    if (s_counters_seen) {
        s_anchor.consumed_ml = s_last_consumed_ml;
        s_anchor.distance_m  = s_last_distance_m;
        s_baseline_pending   = false;
    } else {
        s_baseline_pending   = true;
    }

    ESP_LOGI(TAG, "якорь установлен: %.1f л, %.1f миль = %lu км",
             liters_in_tank, odo_miles, (unsigned long)s_anchor.odo_km);
    return save_to_nvs();
}

/* ------------------------------------------------------------------------- */
/*  Чтение                                                                   */
/* ------------------------------------------------------------------------- */

bool fuel_anchor_get_liters(float *liters)
{
    if (liters == NULL || !s_have_current || !s_anchor.valid) {
        return false;
    }
    *liters = s_liters;
    return true;
}

bool fuel_anchor_get_odo(uint32_t *odo_km)
{
    if (odo_km == NULL || !s_have_current || !s_anchor.valid) {
        return false;
    }
    *odo_km = s_odo_km;
    return true;
}

const fuel_anchor_t *fuel_anchor_get(void)
{
    return &s_anchor;
}

bool fuel_anchor_is_real(void)
{
    return s_anchor.valid;
}
