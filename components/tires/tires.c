/*
 * tires — профили резины. См. tires.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tires.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "esp_log.h"

static const char *TAG = "TIRES";

static tire_profile_t s_profiles[TIRES_MAX];
static int            s_count = 0;

/* ------------------------------------------------------------------------- */

static void set_defaults(void)
{
    s_count = 0;

    /* Разумный стартовый набор под реальные комплекты Алексея.
     * Коэффициенты примерные — человек поправит под факт. */
    struct { const char *a; uint16_t h, g; } def[] = {
        { "зимняя новая",    100, 110 },
        { "зимняя злая",     100, 112 },
        { "летняя широкая",  100, 108 },
        { "летняя город",    100, 106 },
    };

    for (size_t i = 0; i < sizeof(def) / sizeof(def[0]) && s_count < TIRES_MAX; i++) {
        snprintf(s_profiles[s_count].alias, TIRES_ALIAS_LEN, "%s", def[i].a);
        s_profiles[s_count].speed_hud = def[i].h;
        s_profiles[s_count].speed_gps = def[i].g;
        s_count++;
    }
}

static void save_to_file(void)
{
    FILE *f = fopen(TIRES_FILE, "w");
    if (f == NULL) {
        ESP_LOGW(TAG, "не открыть %s для записи", TIRES_FILE);
        return;
    }

    fprintf(f, "# алиас;скорость_по_HUD;скорость_по_GPS\n");
    for (int i = 0; i < s_count; i++) {
        fprintf(f, "%s;%u;%u\n",
                s_profiles[i].alias,
                (unsigned)s_profiles[i].speed_hud,
                (unsigned)s_profiles[i].speed_gps);
    }
    fclose(f);
    ESP_LOGI(TAG, "профили сохранены (%d)", s_count);
}

esp_err_t tires_init(void)
{
    s_count = 0;

    FILE *f = fopen(TIRES_FILE, "r");
    if (f == NULL) {
        ESP_LOGI(TAG, "файла нет — создаю дефолтный набор");
        set_defaults();
        save_to_file();
        return ESP_OK;
    }

    char line[128];
    while (fgets(line, sizeof(line), f) != NULL && s_count < TIRES_MAX) {
        /* Пропускаем комментарии и пустые строки. */
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }

        char alias[TIRES_ALIAS_LEN] = "";
        unsigned h = 0, g = 0;
        if (sscanf(line, "%47[^;];%u;%u", alias, &h, &g) == 3 && alias[0] != 0) {
            snprintf(s_profiles[s_count].alias, TIRES_ALIAS_LEN, "%s", alias);
            s_profiles[s_count].speed_hud = (uint16_t)h;
            s_profiles[s_count].speed_gps = (uint16_t)g;
            s_count++;
        }
    }
    fclose(f);

    if (s_count == 0) {
        ESP_LOGW(TAG, "файл пуст — создаю дефолтный набор");
        set_defaults();
        save_to_file();
    }

    ESP_LOGI(TAG, "профилей резины: %d", s_count);
    for (int i = 0; i < s_count; i++) {
        ESP_LOGI(TAG, "  [%d] %s: HUD %u / GPS %u -> x%.4f", i,
                 s_profiles[i].alias,
                 (unsigned)s_profiles[i].speed_hud,
                 (unsigned)s_profiles[i].speed_gps,
                 (double)tires_factor(&s_profiles[i]));
    }
    return ESP_OK;
}

int tires_count(void)
{
    return s_count;
}

const tire_profile_t *tires_get(int idx)
{
    if (idx < 0 || idx >= s_count) {
        return NULL;
    }
    return &s_profiles[idx];
}

esp_err_t tires_save(const char *alias, uint16_t speed_hud, uint16_t speed_gps)
{
    if (alias == NULL || alias[0] == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Уже есть такой алиас — обновляем скорости. */
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_profiles[i].alias, alias) == 0) {
            s_profiles[i].speed_hud = speed_hud;
            s_profiles[i].speed_gps = speed_gps;
            save_to_file();
            ESP_LOGI(TAG, "профиль '%s' обновлён: HUD %u / GPS %u",
                     alias, (unsigned)speed_hud, (unsigned)speed_gps);
            return ESP_OK;
        }
    }

    if (s_count >= TIRES_MAX) {
        ESP_LOGW(TAG, "профилей уже %d — больше не влезет", TIRES_MAX);
        return ESP_ERR_NO_MEM;
    }

    snprintf(s_profiles[s_count].alias, TIRES_ALIAS_LEN, "%s", alias);
    s_profiles[s_count].speed_hud = speed_hud;
    s_profiles[s_count].speed_gps = speed_gps;
    s_count++;
    save_to_file();

    ESP_LOGI(TAG, "профиль '%s' добавлен: HUD %u / GPS %u",
             alias, (unsigned)speed_hud, (unsigned)speed_gps);
    return ESP_OK;
}

float tires_factor(const tire_profile_t *p)
{
    if (p == NULL || p->speed_hud == 0 || p->speed_gps == 0) {
        return 1.0f;
    }
    return (float)p->speed_gps / (float)p->speed_hud;
}
