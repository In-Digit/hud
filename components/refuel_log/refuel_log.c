/*
 * refuel_log — журнал заправок на SD. См. refuel_log.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "refuel_log.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"

static const char *TAG = "REFUEL_LOG";

#define NVS_NS        "hud"
#define TZ_OFFSET_H   3      /* Москва, как в triplog/fatigue */

static SemaphoreHandle_t s_lock = NULL;

/* ------------------------------------------------------------------------- */

static void local_stamp(char *date, size_t dlen, char *clock, size_t clen)
{
    time_t now = time(NULL);
    time_t local = now + TZ_OFFSET_H * 3600;
    struct tm t;
    gmtime_r(&local, &t);
    snprintf(date, dlen, "%04d-%02d-%02d",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    snprintf(clock, clen, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
}

/* ------------------------------------------------------------------------- */

esp_err_t refuel_log_add(int32_t version, float liters, float price,
                         const char *station, bool manual, uint32_t odo_km)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    char date[16], clock[16];
    local_stamp(date, sizeof(date), clock, sizeof(clock));

    /* Нужен ли заголовок: файла ещё нет. */
    bool need_header = false;
    FILE *probe = fopen(REFUEL_LOG_PATH, "r");
    if (probe != NULL) {
        fseek(probe, 0, SEEK_END);
        need_header = (ftell(probe) == 0);
        fclose(probe);
    } else {
        need_header = true;
    }

    FILE *f = fopen(REFUEL_LOG_PATH, "a");
    if (f == NULL) {
        if (s_lock) xSemaphoreGive(s_lock);
        ESP_LOGW(TAG, "не открыть %s (errno=%d) — карта есть?", REFUEL_LOG_PATH, errno);
        return ESP_FAIL;
    }

    if (need_header) {
        fprintf(f, "# REFUELS v1\n");
        fprintf(f, "version;дата;время;литры;цена;сумма;АЗС;ручной;одометр\n");
    }

    /* Сумма: литры × цена (если цена известна). */
    double sum = 0.0;
    if (price > 0.0f) {
        sum = (double)liters * (double)price;
    }

    /* Запятая в дробных — чтобы Excel не ломался? Нет: в CSV с ';'
     * десятичная точка не мешает, а парсер надёжнее. */
    fprintf(f, "%ld;%s;%s;%.2f;%.2f;%.2f;%s;%d;%lu\n",
            (long)version, date, clock,
            (double)liters, (double)price, sum,
            (station != NULL && station[0] != 0) ? station : "-",
            manual ? 1 : 0, (unsigned long)odo_km);

    fflush(f);
    fclose(f);

    if (s_lock) xSemaphoreGive(s_lock);

    ESP_LOGI(TAG, "журнал: version=%ld %.2f л по %.2f (ручной=%d) %s",
             (long)version, (double)liters, (double)price,
             (int)manual, (station && station[0]) ? station : "-");
    return ESP_OK;
}

bool refuel_log_has_version(int32_t version)
{
    if (version <= 0) {
        return false;
    }

    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        return false;
    }

    FILE *f = fopen(REFUEL_LOG_PATH, "r");
    if (f == NULL) {
        if (s_lock) xSemaphoreGive(s_lock);
        return false;   /* журнала нет — дублей нет */
    }

    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        long v = 0;
        if (sscanf(line, "%ld;", &v) == 1 && v == (long)version) {
            found = true;
            break;
        }
    }
    fclose(f);
    if (s_lock) xSemaphoreGive(s_lock);

    if (found) {
        ESP_LOGW(TAG, "чек version=%ld уже есть в журнале — дубль",
                 (long)version);
    }
    return found;
}

int refuel_log_count(void)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        return 0;
    }

    FILE *f = fopen(REFUEL_LOG_PATH, "r");
    if (f == NULL) {
        if (s_lock) xSemaphoreGive(s_lock);
        return 0;
    }

    char line[256];
    int n = 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        n++;
    }
    fclose(f);
    if (s_lock) xSemaphoreGive(s_lock);
    return n;
}

esp_err_t refuel_log_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    ESP_LOGI(TAG, "журнал заправок: %d записей", refuel_log_count());
    return ESP_OK;
}
