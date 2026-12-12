/*
 * weather — реализация. См. weather.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "weather.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include <time.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "WEATHER";

#define NVS_NS   "hud"
#define NVS_KEY  "weather"

#define RESP_MAX 3072

static weather_t s_w = {0};
static char s_resp[RESP_MAX];

/* ------------------------------------------------------------------------- */
/*  Кэш в NVS                                                                */
/* ------------------------------------------------------------------------- */

static void cache_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, NVS_KEY, &s_w, sizeof(s_w));
        nvs_commit(h);
        nvs_close(h);
    }
}

static void cache_load(void)
{
    nvs_handle_t h;
    size_t len = sizeof(s_w);
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, NVS_KEY, &s_w, &len) == ESP_OK && len == sizeof(s_w)) {
            /* ВАЖНО: valid=false после загрузки. cached данные есть, но на
             * экране их показывать нельзя, пока не перезапросим и не
             * подтвердим, что они актуальные. Ранее fetched_us хранил аптайм
             * — после перезагрузки возраст «0 минут» и кэш казался свежим
             * вечно (погода стояла днями). Теперь: valid=false -> 
             * weather_fresh()=false -> первый же выход в сеть перезапросит. */
            s_w.valid = false;
            ESP_LOGI(TAG, "кэш: %d° (старый) — не показываю, пока не обновлю",
                     s_w.temp_c);
        } else {
            memset(&s_w, 0, sizeof(s_w));
        }
        nvs_close(h);
    }
}

/* ------------------------------------------------------------------------- */
/*  HTTP                                                                     */
/* ------------------------------------------------------------------------- */

static esp_err_t http_event(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        size_t used = strlen(s_resp);
        size_t room = RESP_MAX - used - 1;
        if (room > 0 && e->data_len > 0) {
            size_t n = (size_t)e->data_len < room ? (size_t)e->data_len : room;
            memcpy(s_resp + used, e->data, n);
            s_resp[used + n] = '\0';
        }
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/*  Разбор                                                                   */
/* ------------------------------------------------------------------------- */

static bool code_is_precip(int code)
{
    /* Дождь, морось, снег, ливни, ледяные осадки. */
    if (code >= 51 && code <= 67) return true;   /* морось, замерзающая, дождь */
    if (code >= 71 && code <= 77) return true;   /* снег */
    if (code >= 80 && code <= 82) return true;   /* ливни */
    if (code >= 85 && code <= 86) return true;   /* снегопад */
    if (code >= 95 && code <= 99) return true;   /* гроза */
    return false;
}

static bool code_is_ice(int code)
{
    return code == WMO_FREEZING_DRIZZLE_L || code == WMO_FREEZING_DRIZZLE_H ||
           code == WMO_FREEZING_RAIN_L    || code == WMO_FREEZING_RAIN_H;
}

/* Короткое человеческое описание. */
static const char *code_text(int code)
{
    if (code == 0)                        return "ясно";
    if (code == 1)                        return "почти ясно";
    if (code == 2)                        return "переменно";
    if (code == 3)                        return "пасмурно";
    if (code == 45 || code == 48)         return "туман";
    if (code >= 51 && code <= 55)         return "морось";
    if (code == 56 || code == 57)         return "ледяная морось";
    if (code == 61)                       return "слабый дождь";
    if (code == 63)                       return "дождь";
    if (code == 65)                       return "сильный дождь";
    if (code == 66 || code == 67)         return "ледяной дождь";
    if (code == 71)                       return "слабый снег";
    if (code == 73)                       return "снег";
    if (code == 75)                       return "сильный снег";
    if (code == 77)                       return "снежная крупа";
    if (code >= 80 && code <= 82)         return "ливень";
    if (code == 85 || code == 86)         return "снегопад";
    if (code >= 95)                       return "гроза";
    return "?";
}

/* ------------------------------------------------------------------------- */

void weather_init(void)
{
    memset(&s_w, 0, sizeof(s_w));
    cache_load();
}

esp_err_t weather_fetch(double lat, double lon)
{
    s_resp[0] = '\0';

    char url[320];
    /* HTTPS. Раньше здесь стоял HTTP с комментарием «HTTPS НЕЛЬЗЯ»:
     * TLS ронял SDIO-линк к C6 (H_SDIO_DRV: Unrecoverable host sdio state).
     *
     * Причина найдена 2026-12-12: баг esp_hosted EHM-250 — TX-мемпул со
     * страйдом 1600 байт в PSRAM не проходил проверку выравнивания DMA
     * при L2 cache line 128B, каждый второй пакет отбрасывался. Любой
     * поток данных (TLS, FTP) валил связку.
     *
     * Исправлено в esp_hosted 2.13.0. Проверено: 5/5 TLS-рукопожатий
     * и 2 МБ потока через TLS — ноль ошибок SDIO.
     *
     * Теперь погода идёт по HTTPS с проверкой сертификата. */
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast"
             "?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,precipitation,weather_code,wind_speed_10m"
             "&daily=temperature_2m_max,temperature_2m_min"
             "&forecast_days=1&timezone=auto",
             lat, lon);

    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = http_event,
        .disable_auto_redirect = true,
        .timeout_ms = 15000,
        .buffer_size = 1024,
        /* Проверка сертификата по встроенному бандлу корневых CA. */
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (cli == NULL) {
        return ESP_FAIL;
    }

    esp_err_t err = esp_http_client_perform(cli);
    int status = esp_http_client_get_status_code(cli);
    esp_http_client_cleanup(cli);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "запрос не удался: %s", esp_err_to_name(err));
        return err;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d", status);
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(s_resp);
    if (root == NULL) {
        ESP_LOGW(TAG, "ответ не разобран (%u байт)", (unsigned)strlen(s_resp));
        return ESP_FAIL;
    }

    weather_t w = {0};
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    if (cur != NULL) {
        cJSON *t = cJSON_GetObjectItem(cur, "temperature_2m");
        cJSON *p = cJSON_GetObjectItem(cur, "precipitation");
        cJSON *c = cJSON_GetObjectItem(cur, "weather_code");
        cJSON *v = cJSON_GetObjectItem(cur, "wind_speed_10m");

        if (t && cJSON_IsNumber(t)) w.temp_c = (int)(t->valuedouble + (t->valuedouble < 0 ? -0.5 : 0.5));
        if (c && cJSON_IsNumber(c)) w.code = c->valueint;
        if (v && cJSON_IsNumber(v)) w.wind_ms = (int)(v->valuedouble + 0.5);

        w.precipitation = code_is_precip(w.code);
        if (p && cJSON_IsNumber(p) && p->valuedouble > 0.0) {
            w.precipitation = true;
        }
        w.ice = code_is_ice(w.code);
        /* Страховка: около нуля и мокро — тоже скользко. */
        if (!w.ice && w.precipitation && w.temp_c >= -3 && w.temp_c <= 2) {
            w.ice = true;
        }
    }

    cJSON *daily = cJSON_GetObjectItem(root, "daily");
    if (daily != NULL) {
        cJSON *mx = cJSON_GetObjectItem(daily, "temperature_2m_max");
        cJSON *mn = cJSON_GetObjectItem(daily, "temperature_2m_min");
        if (mx && cJSON_IsArray(mx) && cJSON_GetArraySize(mx) > 0) {
            cJSON *v = cJSON_GetArrayItem(mx, 0);
            if (cJSON_IsNumber(v)) w.tmax_c = (int)(v->valuedouble + 0.5);
        }
        if (mn && cJSON_IsArray(mn) && cJSON_GetArraySize(mn) > 0) {
            cJSON *v = cJSON_GetArrayItem(mn, 0);
            if (cJSON_IsNumber(v)) w.tmin_c = (int)(v->valuedouble + (v->valuedouble < 0 ? -0.5 : 0.5));
        }
    }
    if (w.tmax_c == 0 && w.tmin_c == 0) {
        w.tmax_c = w.tmin_c = w.temp_c;
    }

    cJSON_Delete(root);

    w.valid = true;
    w.fetched_us = esp_timer_get_time();
    w.fetched_epoch = (int64_t)time(NULL);
    s_w = w;
    cache_save();

    ESP_LOGI(TAG, "погода: %d° (от %d до %d), %s, ветер %d м/с%s",
             s_w.temp_c, s_w.tmin_c, s_w.tmax_c, code_text(s_w.code),
             s_w.wind_ms, s_w.ice ? ", ГОЛОЛЁД" : "");
    return ESP_OK;
}

const weather_t *weather_get(void) { return &s_w; }

bool weather_fresh(uint32_t max_age_sec)
{
    if (!s_w.valid) {
        return false;
    }
    /* Нет реальной метки (старый формат/часы не шли) — не считаем свежими. */
    if (s_w.fetched_epoch <= 0) {
        return false;
    }
    int64_t now_epoch = (int64_t)time(NULL);
    if (now_epoch <= 0) {
        return false;
    }
    return (now_epoch - s_w.fetched_epoch) <= (int64_t)max_age_sec;
}

void weather_text(char *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return;
    }
    if (!s_w.valid) {
        snprintf(buf, len, "новостей о погоде нет");
        return;
    }

    char wind[24] = "";
    if (s_w.wind_ms >= 8) {
        snprintf(wind, sizeof(wind), ", ветер %d м/с", s_w.wind_ms);
    }

    /* Коротко: в движении читать некогда. */
    if (s_w.tmin_c == s_w.tmax_c) {
        snprintf(buf, len, "%+d°%s, %s%s",
                 s_w.temp_c, "", code_text(s_w.code), wind);
    } else {
        snprintf(buf, len, "%+d..%+d°, %s%s",
                 s_w.tmin_c, s_w.tmax_c, code_text(s_w.code), wind);
    }

    if (s_w.ice) {
        size_t used = strlen(buf);
        if (used + 11 < len) {
            snprintf(buf + used, len - used, ", гололёд");
        }
    }
}
