/*
 * ui_config — реализация. См. ui_config.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ui_config.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>

#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "UICONF";

/* ------------------------------------------------------------------------- */
/*  Помощники: читаем число, если ключа нет — оставляем дефолт               */
/* ------------------------------------------------------------------------- */

static void get_u32(cJSON *root, const char *key, uint32_t *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (uint32_t)it->valuedouble;
    }
}

static void get_f32(cJSON *root, const char *key, float *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (float)it->valuedouble;
    }
}

static void get_i32(cJSON *root, const char *key, int *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (int)it->valuedouble;
    }
}

static void get_i8(cJSON *root, const char *key, int8_t *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (int8_t)it->valuedouble;
    }
}

static void get_u8(cJSON *root, const char *key, uint8_t *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (uint8_t)it->valuedouble;
    }
}

static void get_u16(cJSON *root, const char *key, uint16_t *dst)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(it)) {
        *dst = (uint16_t)it->valuedouble;
    }
}

/* ------------------------------------------------------------------------- */
/*  Чтение                                                                   */
/* ------------------------------------------------------------------------- */

esp_err_t ui_config_load(hud_state_t *st, bool create_if_missing)
{
    if (st == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    FILE *f = fopen(UI_CONFIG_PATH, "rb");
    if (f == NULL) {
        ESP_LOGW(TAG, "%s нет (errno=%d) — работаю на дефолтах", UI_CONFIG_PATH, errno);
        if (create_if_missing) {
            esp_err_t err = ui_config_save(st);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "создан %s с дефолтами", UI_CONFIG_PATH);
            } else {
                ESP_LOGW(TAG, "не удалось создать файл: %s", esp_err_to_name(err));
            }
        }
        return ESP_ERR_NOT_FOUND;
    }

    /* Читаем целиком. Файл маленький (~1.5 КБ). */
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (root == NULL) {
        /* Битый файл НЕ перезаписываем: там могут быть правки пользователя. */
        ESP_LOGE(TAG, "ошибка разбора JSON — работаю на дефолтах, файл не трогаю");
        return ESP_ERR_INVALID_ARG;
    }

    /* ---- Цвета ---- */
    get_u32(root, "COLOR_CYAN",   &st->colorCyan);
    get_u32(root, "COLOR_ORANGE", &st->colorOrange);
    get_u32(root, "COLOR_RED",    &st->colorRed);
    get_u32(root, "COLOR_GREEN",  &st->colorGreen);
    get_u32(root, "COLOR_BLUE",   &st->colorBlue);
    get_u32(root, "COLOR_YELLOW", &st->colorYellow);
    get_u32(root, "COLOR_STALE",  &st->colorStale);

    /* ---- Пороги ---- */
    get_f32(root, "FUEL_YELLOW_THRESHOLD",   &st->fuelYellowThreshold);
    get_f32(root, "FUEL_RED_THRESHOLD",      &st->fuelRedThreshold);
    get_f32(root, "FUEL_CRITICAL_THRESHOLD", &st->fuelCriticalThreshold);
    get_f32(root, "USEFUL_TANK_LITERS",      &st->usefulTankLiters);
    get_f32(root, "BATT_LOW_THRESHOLD",      &st->battLowThreshold);
    get_f32(root, "BATT_HIGH_THRESHOLD",     &st->battHighThreshold);

    get_i8(root, "TEMP_COLD",   &st->tempCold);
    get_i8(root, "TEMP_NORMAL", &st->tempNormal);
    get_i8(root, "TEMP_WARM",   &st->tempWarm);
    get_i8(root, "TEMP_HOT",    &st->tempHot);

    get_u8(root, "SPEED_LOW",        &st->speedLow);
    get_u8(root, "SPEED_MID_LOW",    &st->speedMidLow);
    get_u8(root, "SPEED_MID_HIGH",   &st->speedMidHigh);
    get_u8(root, "SPEED_HIGH_LOW",   &st->speedHighLow);
    get_u8(root, "SPEED_HIGH_HIGH",  &st->speedHighHigh);
    get_u8(root, "SPEED_VHIGH_LOW",  &st->speedVHighLow);
    get_u8(root, "SPEED_VHIGH_HIGH", &st->speedVHighHigh);

    get_u16(root, "RPM_BLUE_MAX",   &st->rpmBlueMax);
    get_u16(root, "RPM_CYAN_MAX",   &st->rpmCyanMax);
    get_u16(root, "RPM_YELLOW_MAX", &st->rpmYellowMax);

    get_u8(root, "LPH_BLUE_MAX",   &st->lphBlueMax);
    get_u8(root, "LPH_CYAN_MAX",   &st->lphCyanMax);
    get_u8(root, "LPH_YELLOW_MAX", &st->lphYellowMax);

    /* ---- Диапазоны шкал ---- */
    get_i32(root, "FUEL_MIN",  &st->fuelMin);
    get_i32(root, "FUEL_MAX",  &st->fuelMax);
    get_i32(root, "FUEL_STEP", &st->fuelStep);
    get_i32(root, "RANGE_MIN", &st->rangeMin);
    get_i32(root, "RANGE_MAX", &st->rangeMax);
    get_i32(root, "RANGE_STEP", &st->rangeStep);
    get_f32(root, "BATT_MIN",  &st->battMin);
    get_f32(root, "BATT_MAX",  &st->battMax);
    get_f32(root, "BATT_STEP", &st->battStep);
    get_i32(root, "TEMP_MIN",  &st->tempMin);
    get_i32(root, "TEMP_MAX",  &st->tempMax);
    get_i32(root, "TEMP_STEP", &st->tempStep);
    get_i32(root, "SPEED_MIN", &st->speedMin);
    get_i32(root, "SPEED_MAX", &st->speedMax);
    get_i32(root, "SPEED_STEP", &st->speedStep);
    get_i32(root, "RPM_MIN",   &st->rpmMin);
    get_i32(root, "RPM_MAX",   &st->rpmMax);
    get_i32(root, "RPM_STEP",  &st->rpmStep);
    get_i32(root, "TRIPM_MIN", &st->tripMMin);
    get_i32(root, "TRIPM_MAX", &st->tripMMax);
    get_i32(root, "TRIPM_STEP", &st->tripMStep);
    get_i32(root, "LPH_MIN",   &st->lphMin);
    get_i32(root, "LPH_MAX",   &st->lphMax);
    get_f32(root, "LPH_STEP",  &st->lphStep);

    /* ---- Миграция: ключа REFUEL_URL может ещё не быть ----
     * В уже существующем файле его нет (ключ появился 2026-12-15).
     * Дописываем дефолт, чтобы было что править с ПК. Значения только
     * что прочитаны из файла — перезапись их не меняет. */
    bool need_url = !cJSON_IsString(
        cJSON_GetObjectItemCaseSensitive(root, "REFUEL_URL"));

    cJSON_Delete(root);

    if (need_url) {
        ESP_LOGI(TAG, "в файле нет REFUEL_URL — дописываю дефолт");
        ui_config_save(st);
    }

    ESP_LOGI(TAG, "настройки загружены из %s", UI_CONFIG_PATH);
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/*  Запись                                                                   */
/* ------------------------------------------------------------------------- */

esp_err_t ui_config_get_refuel_url(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    snprintf(out, out_len, "%s", UI_CONFIG_REFUEL_URL_DEFAULT);

    FILE *f = fopen(UI_CONFIG_PATH, "rb");
    if (f == NULL) {
        ESP_LOGI(TAG, "ui_config нет — REFUEL_URL беру дефолтный");
        return ESP_ERR_NOT_FOUND;
    }

    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (root == NULL) {
        ESP_LOGW(TAG, "ui_config битый — REFUEL_URL дефолтный");
        return ESP_ERR_NOT_FOUND;
    }

    cJSON *url = cJSON_GetObjectItemCaseSensitive(root, "REFUEL_URL");
    esp_err_t ret = ESP_ERR_NOT_FOUND;
    if (cJSON_IsString(url) && url->valuestring != NULL &&
        url->valuestring[0] != 0 &&
        strncmp(url->valuestring, "http", 4) == 0) {
        snprintf(out, out_len, "%s", url->valuestring);
        ret = ESP_OK;
    } else {
        ESP_LOGW(TAG, "REFUEL_URL пуст или не http — беру дефолтный");
    }

    cJSON_Delete(root);
    return ret;
}

esp_err_t ui_config_save(const hud_state_t *st)
{
    if (st == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddNumberToObject(root, "COLOR_CYAN",   st->colorCyan);
    cJSON_AddNumberToObject(root, "COLOR_ORANGE", st->colorOrange);
    cJSON_AddNumberToObject(root, "COLOR_RED",    st->colorRed);
    cJSON_AddNumberToObject(root, "COLOR_GREEN",  st->colorGreen);
    cJSON_AddNumberToObject(root, "COLOR_BLUE",   st->colorBlue);
    cJSON_AddNumberToObject(root, "COLOR_YELLOW", st->colorYellow);
    cJSON_AddNumberToObject(root, "COLOR_STALE",  st->colorStale);

    cJSON_AddNumberToObject(root, "FUEL_YELLOW_THRESHOLD",   st->fuelYellowThreshold);
    cJSON_AddNumberToObject(root, "FUEL_RED_THRESHOLD",      st->fuelRedThreshold);
    cJSON_AddNumberToObject(root, "FUEL_CRITICAL_THRESHOLD", st->fuelCriticalThreshold);
    cJSON_AddNumberToObject(root, "USEFUL_TANK_LITERS",      st->usefulTankLiters);
    cJSON_AddNumberToObject(root, "BATT_LOW_THRESHOLD",      st->battLowThreshold);
    cJSON_AddNumberToObject(root, "BATT_HIGH_THRESHOLD",     st->battHighThreshold);

    cJSON_AddNumberToObject(root, "TEMP_COLD",   st->tempCold);
    cJSON_AddNumberToObject(root, "TEMP_NORMAL", st->tempNormal);
    cJSON_AddNumberToObject(root, "TEMP_WARM",   st->tempWarm);
    cJSON_AddNumberToObject(root, "TEMP_HOT",    st->tempHot);

    cJSON_AddNumberToObject(root, "SPEED_LOW",        st->speedLow);
    cJSON_AddNumberToObject(root, "SPEED_MID_LOW",    st->speedMidLow);
    cJSON_AddNumberToObject(root, "SPEED_MID_HIGH",   st->speedMidHigh);
    cJSON_AddNumberToObject(root, "SPEED_HIGH_LOW",   st->speedHighLow);
    cJSON_AddNumberToObject(root, "SPEED_HIGH_HIGH",  st->speedHighHigh);
    cJSON_AddNumberToObject(root, "SPEED_VHIGH_LOW",  st->speedVHighLow);
    cJSON_AddNumberToObject(root, "SPEED_VHIGH_HIGH", st->speedVHighHigh);

    cJSON_AddNumberToObject(root, "RPM_BLUE_MAX",   st->rpmBlueMax);
    cJSON_AddNumberToObject(root, "RPM_CYAN_MAX",   st->rpmCyanMax);
    cJSON_AddNumberToObject(root, "RPM_YELLOW_MAX", st->rpmYellowMax);

    cJSON_AddNumberToObject(root, "LPH_BLUE_MAX",   st->lphBlueMax);
    cJSON_AddNumberToObject(root, "LPH_CYAN_MAX",   st->lphCyanMax);
    cJSON_AddNumberToObject(root, "LPH_YELLOW_MAX", st->lphYellowMax);

    cJSON_AddNumberToObject(root, "FUEL_MIN",   st->fuelMin);
    cJSON_AddNumberToObject(root, "FUEL_MAX",   st->fuelMax);
    cJSON_AddNumberToObject(root, "FUEL_STEP",  st->fuelStep);
    cJSON_AddNumberToObject(root, "RANGE_MIN",  st->rangeMin);
    cJSON_AddNumberToObject(root, "RANGE_MAX",  st->rangeMax);
    cJSON_AddNumberToObject(root, "RANGE_STEP", st->rangeStep);
    cJSON_AddNumberToObject(root, "BATT_MIN",   st->battMin);
    cJSON_AddNumberToObject(root, "BATT_MAX",   st->battMax);
    cJSON_AddNumberToObject(root, "BATT_STEP",  st->battStep);
    cJSON_AddNumberToObject(root, "TEMP_MIN",   st->tempMin);
    cJSON_AddNumberToObject(root, "TEMP_MAX",   st->tempMax);
    cJSON_AddNumberToObject(root, "TEMP_STEP",  st->tempStep);
    cJSON_AddNumberToObject(root, "SPEED_MIN",  st->speedMin);
    cJSON_AddNumberToObject(root, "SPEED_MAX",  st->speedMax);
    cJSON_AddNumberToObject(root, "SPEED_STEP", st->speedStep);
    cJSON_AddNumberToObject(root, "RPM_MIN",    st->rpmMin);
    cJSON_AddNumberToObject(root, "RPM_MAX",    st->rpmMax);
    cJSON_AddNumberToObject(root, "RPM_STEP",   st->rpmStep);
    cJSON_AddNumberToObject(root, "TRIPM_MIN",  st->tripMMin);
    cJSON_AddNumberToObject(root, "TRIPM_MAX",  st->tripMMax);
    cJSON_AddNumberToObject(root, "TRIPM_STEP", st->tripMStep);
    cJSON_AddNumberToObject(root, "LPH_MIN",    st->lphMin);
    cJSON_AddNumberToObject(root, "LPH_MAX",    st->lphMax);
    cJSON_AddNumberToObject(root, "LPH_STEP",   st->lphStep);

    /* Адрес сервера чеков. В созданный файл пишем дефолт, чтобы было
     * что править; дальше читается из файла (см. ui_config_get_refuel_url). */
    cJSON_AddStringToObject(root, "REFUEL_URL", UI_CONFIG_REFUEL_URL_DEFAULT);

    char *text = cJSON_Print(root);
    cJSON_Delete(root);
    if (text == NULL) {
        return ESP_ERR_NO_MEM;
    }

    FILE *f = fopen(UI_CONFIG_PATH, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "не открыть %s для записи (errno=%d)", UI_CONFIG_PATH, errno);
        cJSON_free(text);
        return ESP_FAIL;
    }

    size_t len = strlen(text);
    size_t written = fwrite(text, 1, len, f);
    fclose(f);
    cJSON_free(text);

    if (written != len) {
        ESP_LOGE(TAG, "записано %u из %u байт", (unsigned)written, (unsigned)len);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "записано %u байт в %s", (unsigned)len, UI_CONFIG_PATH);
    return ESP_OK;
}
