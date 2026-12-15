/*
 * stations — алиасы АЗС. См. stations.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "stations.h"

#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "STATIONS";

#define NVS_NS       "hud"
#define NVS_KEY      "stations"
#define NVS_KEY_SEL  "station_sel"

/* Дефолтный список: первая запись из реального чека Алексея. */
static const char *DEFAULT_STATION =
    "АЗС 10029 - Петергоф, Астрономическая 11";

static void normalize(const char *in, char *out, size_t out_len);

static char s_list[STATIONS_MAX][STATIONS_ALIAS_LEN];
static int  s_count = 0;
static SemaphoreHandle_t s_mutex = NULL;

/* ------------------------------------------------------------------------- */

static void save(void)
{
    /* Склеиваем в одну строку через '\n'. */
    static char buf[STATIONS_MAX * STATIONS_ALIAS_LEN + 1];
    size_t pos = 0;
    buf[0] = 0;
    for (int i = 0; i < s_count; i++) {
        int n = snprintf(buf + pos, sizeof(buf) - pos, "%s%s",
                         (i == 0) ? "" : "\n", s_list[i]);
        if (n <= 0) break;
        pos += (size_t)n;
        if (pos >= sizeof(buf) - 1) break;
    }

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY, buf);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---- SD-файл: список АЗС (источник правды) ---- */

static void save_to_file(void)
{
    FILE *f = fopen(STATIONS_FILE, "w");
    if (f == NULL) {
        ESP_LOGW(TAG, "не открыть %s для записи", STATIONS_FILE);
        return;
    }

    fprintf(f, "# алиас АЗС; один на строку, # — комментарий\n");
    for (int i = 0; i < s_count; i++) {
        fprintf(f, "%s\n", s_list[i]);
    }
    fclose(f);
    ESP_LOGI(TAG, "список АЗС сохранён на карту (%d)", s_count);
}

/* Загрузить из файла. true — файл был и что-то дал. */
static bool load_from_file(void)
{
    FILE *f = fopen(STATIONS_FILE, "r");
    if (f == NULL) {
        return false;
    }

    s_count = 0;
    char line[STATIONS_ALIAS_LEN * 2];
    while (fgets(line, sizeof(line), f) != NULL && s_count < STATIONS_MAX) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        /* Убрать перевод строки. */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = 0;
        }
        if (len == 0) {
            continue;
        }
        normalize(line, s_list[s_count], STATIONS_ALIAS_LEN);
        s_count++;
    }
    fclose(f);

    if (s_count == 0) {
        return false;
    }
    ESP_LOGI(TAG, "список АЗС прочитан с карты (%d)", s_count);
    return true;
}

static void load(void)
{
    /* Приоритет: карта (правится с ПК) -> NVS (зеркало) -> дефолт. */
    if (load_from_file()) {
        /* Карта — источник правды; обновляем зеркало в NVS. */
        save();
        return;
    }

    s_count = 0;

    nvs_handle_t h;
    size_t len = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, NVS_KEY, NULL, &len) == ESP_OK && len > 1 && len < 2048) {
            char buf[2048];
            if (nvs_get_str(h, NVS_KEY, buf, &len) == ESP_OK) {
                /* Разбираем по '\n'. */
                char *p = buf;
                while (p != NULL && *p != 0 && s_count < STATIONS_MAX) {
                    char *nl = strchr(p, '\n');
                    if (nl) *nl = 0;
                    if (*p) {
                        normalize(p, s_list[s_count], STATIONS_ALIAS_LEN);
                        s_count++;
                    }
                    p = nl ? nl + 1 : NULL;
                }
            }
        }
        nvs_close(h);
    }

    /* Пустой список — кладём дефолт. */
    if (s_count == 0) {
        snprintf(s_list[0], STATIONS_ALIAS_LEN, "%s", DEFAULT_STATION);
        s_count = 1;
        save();
        ESP_LOGI(TAG, "список пуст — создан дефолтный: %s", s_list[0]);
    }

    /* Карты нет или файл пуст — переносим список на карту, чтобы было
     * что править с ПК. */
    save_to_file();
}

/* ------------------------------------------------------------------------- */

esp_err_t stations_init(void)
{
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) return ESP_ERR_NO_MEM;
    }
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    load();
    int cnt = s_count;
    if (s_mutex) xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "алиасов АЗС: %d", cnt);
    return ESP_OK;
}

int stations_count(void)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    int v = s_count;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return v;
}

const char *stations_get(int idx)
{
    static char out[STATIONS_ALIAS_LEN];
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (idx >= 0 && idx < s_count) {
        snprintf(out, sizeof(out), "%s", s_list[idx]);
    } else {
        out[0] = 0;
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
    return out;
}

/* Привести строку к символам, которые ЕСТЬ в ui_font_BaseFont16.
 * В шрифте только ASCII + кириллица: длинное тире, многоточие, стрелки
 * и прочие «красивости» рисуются квадратиками. Поэтому чистим на входе. */
static void normalize(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    while (*p != 0 && o + 1 < out_len) {
        /* UTF-8: длинное тире U+2014 = E2 80 94, en dash U+2013 = E2 80 93,
         * многоточие U+2026 = E2 80 A6. Все они в шрифте отсутствуют. */
        if (p[0] == 0xE2 && p[1] == 0x80) {
            out[o++] = '-';          /* заменяем на дефис */
            p += 3;
            continue;
        }
        out[o++] = (char)*p++;
    }
    out[o] = 0;
}

esp_err_t stations_add(const char *alias)
{
    if (alias == NULL || alias[0] == 0) return ESP_ERR_INVALID_ARG;

    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);

    /* Уже есть? */
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_list[i], alias) == 0) {
            if (s_mutex) xSemaphoreGive(s_mutex);
            return ESP_OK;
        }
    }
    if (s_count >= STATIONS_MAX) {
        if (s_mutex) xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "список АЗС полон (%d)", STATIONS_MAX);
        return ESP_ERR_NO_MEM;
    }

    normalize(alias, s_list[s_count], STATIONS_ALIAS_LEN);
    s_count++;
    save();
    save_to_file();
    if (s_mutex) xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "добавлен алиас АЗС: %s", alias);
    return ESP_OK;
}

void stations_set_selected(int idx)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (idx < 0 || idx >= s_count) {
        if (s_mutex) xSemaphoreGive(s_mutex);
        return;
    }

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY_SEL, s_list[idx]);
        nvs_commit(h);
        nvs_close(h);
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
}

int stations_get_selected(void)
{
    char alias[STATIONS_ALIAS_LEN] = "";

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(alias);
        nvs_get_str(h, NVS_KEY_SEL, alias, &len);
        nvs_close(h);
    }

    if (alias[0] == 0) {
        return 0;
    }

    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    int idx = 0;
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_list[i], alias) == 0) {
            idx = i;
            break;
        }
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
    return idx;
}

int stations_find(const char *needle)
{
    if (needle == NULL || needle[0] == 0) return -1;

    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    int found = -1;
    for (int i = 0; i < s_count; i++) {
        if (strstr(s_list[i], needle) != NULL) {
            found = i;
            break;
        }
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
    return found;
}
