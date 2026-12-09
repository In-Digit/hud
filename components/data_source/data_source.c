/*
 * data_source — реализация. См. data_source.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "data_source.h"

#include <string.h>
#include <math.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "DATA";

#define UDP_PORT            5000
#define SYNTH_PERIOD_MS     250      /* 4 Гц — как шлюз */
#define TASK_STACK          6144

static SemaphoreHandle_t s_lock;
static hud_telemetry_t   s_latest;
static bool              s_have_data;
static uint32_t          s_packets;
static uint32_t          s_errors;
static int64_t           s_last_us;

/* Отслеживание «мозга» отдельно: шлюз и мозг делят один буфер s_latest,
 * потому живучесть мозга из s_last_us не вывести — свой счётчик. */
static bool              s_brain_seen;
static int64_t           s_brain_last_us;
static data_source_mode_t s_mode = DATA_SOURCE_SYNTH;
static volatile bool     s_running;
static TaskHandle_t      s_task;

/* ------------------------------------------------------------------------- */
/*  Генератор настоящего пакета шлюза                                        */
/* ------------------------------------------------------------------------- */
/*
 * Формирует 52-байт пакет по спецификации esp-router2 (udp_core.h):
 * header 5 + маска 8 + данные 39. Маска полная, поля по возрастанию битов.
 * "Нет данных" кодируется сентинелами — ровно как у настоящего шлюза.
 */
static void synth_build_gateway(uint8_t *buf, int *out_len, float t)
{
    /* Сценарий: разгон-круиз-торможение. */
    float speed_f = 55.0f + 40.0f * sinf(t * 0.25f);
    if (speed_f < 0.0f) speed_f = 0.0f;
    uint8_t speed = (uint8_t)(speed_f + 0.5f);

    float rpm_f = (speed > 1) ? (900.0f + speed_f * 38.0f + 120.0f * sinf(t * 1.7f)) : 780.0f;
    if (rpm_f > 6500.0f) rpm_f = 6500.0f;
    uint16_t rpm = (uint16_t)rpm_f;

    float coolant = 88.0f + 5.0f * sinf(t * 0.05f);
    float voltage = 13.9f + 0.3f * sinf(t * 0.7f);
    float maf     = (speed > 1) ? (3.5f + speed_f * 0.16f) : 3.0f;
    float lph     = maf * 0.32653f;

    static uint64_t fuel_ml = 0;
    static uint64_t dist_m  = 0;
    static float    last_t  = 0.0f;
    float dt = (last_t > 0.0f) ? (t - last_t) : 0.25f;
    last_t = t;

    if (dt > 0.0f) {
        fuel_ml += (uint64_t)(lph / 3600.0f * dt * 1000.0f);
        dist_m  += (uint64_t)(speed_f / 3.6f * dt);
    }

    uint8_t gear = 0xFF;
    if (speed > 70)      gear = 4;
    else if (speed > 45) gear = 3;
    else if (speed > 22) gear = 2;
    else if (speed > 2)  gear = 1;
    else                 gear = 0;

    int pos = 0;
    memset(buf, 0, HUD_PROTO_PKT_MAX);

    buf[pos++] = HUD_PROTO_MAGIC;
    buf[pos++] = HUD_PROTO_SRC_GATEWAY;
    buf[pos++] = 0xFF;                       /* broadcast */
    buf[pos++] = (uint8_t)((int)(t * 4) & 0xFF);
    buf[pos++] = 8;                          /* mask_len */

    uint8_t *mask = &buf[pos];
    pos += 8;
    memset(mask, 0, 8);
    for (int b = 0; b <= 17; b++) mask[b / 8] |= (uint8_t)(1u << (b % 8));
    mask[32 / 8] |= (uint8_t)(1u << (32 % 8));
    mask[33 / 8] |= (uint8_t)(1u << (33 % 8));

    /* --- данные по возрастанию битов --- */
    buf[pos++] = (uint8_t)(rpm & 0xFF);              /* 0 rpm */
    buf[pos++] = (uint8_t)((rpm >> 8) & 0xFF);
    buf[pos++] = speed;                              /* 1 speed */
    buf[pos++] = (uint8_t)((int)coolant + 40);       /* 2 coolant */
    buf[pos++] = (uint8_t)(voltage * 10.0f);         /* 3 voltage */
    buf[pos++] = (speed > 1) ? gear : 0;             /* 4 gear */
    buf[pos++] = 90;                                 /* 5 gear_conf */
    buf[pos++] = (uint8_t)(int8_t)22;                /* 6 temp_cabin */
    buf[pos++] = HUD_FLAG_ENGINE_RUNNING | HUD_FLAG_ELM_CONNECTED | HUD_FLAG_ECU_RESPONSIVE;
    buf[pos++] = 45;                                 /* 8 hum_cabin */
    buf[pos++] = (uint8_t)(int8_t)8;                 /* 9 temp_outside */

    uint16_t maf_x100 = (uint16_t)(maf * 100.0f);    /* 10 maf */
    buf[pos++] = (uint8_t)(maf_x100 & 0xFF);
    buf[pos++] = (uint8_t)((maf_x100 >> 8) & 0xFF);

    uint32_t ts = (uint32_t)t;                       /* 11 timestamp */
    buf[pos++] = (uint8_t)(ts & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 8) & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 16) & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 24) & 0xFF);

    buf[pos++] = 60;                                 /* 12 hum_outside */
    buf[pos++] = (uint8_t)(int8_t)5;                 /* 13 temp_glass */
    buf[pos++] = 0;                                  /* 14 condensation */

    uint8_t lph_x5 = (uint8_t)(lph * 5.0f);          /* 15 fuel_rate */
    if (lph_x5 == 0xFF) lph_x5 = 0xFE;
    buf[pos++] = lph_x5;
    buf[pos++] = 45;                                 /* 16 l100_window (9.0) */
    buf[pos++] = 52;                                 /* 17 l100_avg (10.4) */

    for (int i = 0; i < 8; i++) buf[pos++] = (uint8_t)((fuel_ml >> (i * 8)) & 0xFF);
    for (int i = 0; i < 8; i++) buf[pos++] = (uint8_t)((dist_m  >> (i * 8)) & 0xFF);

    *out_len = pos;
}

/* ------------------------------------------------------------------------- */
/*  Внутреннее обновление                                                    */
/* ------------------------------------------------------------------------- */

static void publish(const hud_telemetry_t *t)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    /* Поля с valid_* переносим, счётчики — тоже. */
    s_latest = *t;
    s_have_data = true;
    s_packets++;
    s_last_us = esp_timer_get_time();
    if (t->src_id == HUD_PROTO_SRC_BRAIN) {
        s_brain_seen = true;
        s_brain_last_us = s_last_us;
    }
    xSemaphoreGive(s_lock);
}

static void publish_error(void)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    s_errors++;
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------------- */
/*  Генератор пакета МОЗГА (src 0x01)                                        */
/* ------------------------------------------------------------------------- */
/*
 * Поток мозга НЕ дублирует сырьё: биты 0,1,2,3,7,10,11,32,33 — территория ESP.
 * Мозг шлёт интерпретацию: топливо, запас, одометр, режимы, климат, громкость.
 * Маска ЧАСТИЧНАЯ — только то, что есть (так делает настоящий мозг).
 */
static void synth_build_brain(uint8_t *buf, int *out_len, float t)
{
    int pos = 0;
    memset(buf, 0, HUD_PROTO_PKT_MAX);

    buf[pos++] = HUD_PROTO_MAGIC;
    buf[pos++] = HUD_PROTO_SRC_BRAIN;
    buf[pos++] = 0xFF;
    buf[pos++] = (uint8_t)((int)(t * 10) & 0xFF);   /* 10 Гц */
    buf[pos++] = 8;

    uint8_t *mask = &buf[pos];
    pos += 8;
    memset(mask, 0, 8);

    /* Набор полей, которые отдаёт мозг (биты по STREAM_MAP). */
    const int bits[] = { 4, 5, 6, 7, 8, 9, 11, 28, 29, 30, 31, 32, 33 };
    for (unsigned i = 0; i < sizeof(bits)/sizeof(bits[0]); i++) {
        int b = bits[i];
        mask[b / 8] |= (uint8_t)(1u << (b % 8));
    }

    /* --- данные по возрастанию битов --- */
    /* 4: fuel (литры, целые) — медленно убывает */
    float fuel_l = 42.0f - fmodf(t * 0.02f, 20.0f);
    if (fuel_l < 3.0f) fuel_l = 3.0f;
    buf[pos++] = (uint8_t)(fuel_l + 0.5f);

    /* 5: range_km (uint16) */
    uint16_t range = (uint16_t)(fuel_l * 9.5f);
    buf[pos++] = (uint8_t)(range & 0xFF);
    buf[pos++] = (uint8_t)((range >> 8) & 0xFF);

    /* 6: odo_km (uint32) */
    uint32_t odo = 200175u + (uint32_t)t;
    buf[pos++] = (uint8_t)(odo & 0xFF);
    buf[pos++] = (uint8_t)((odo >> 8) & 0xFF);
    buf[pos++] = (uint8_t)((odo >> 16) & 0xFF);
    buf[pos++] = (uint8_t)((odo >> 24) & 0xFF);

    /* 7: flags (мозг: engine | fuel_exact) */
    buf[pos++] = 0x01 | 0x20;

    /* 8: drive_mode (0..3) */
    buf[pos++] = (uint8_t)((int)(t / 15.0f) % 4);

    /* 9: driving_style */
    buf[pos++] = (uint8_t)((int)(t / 10.0f) % 3);

    /* 11: timestamp */
    uint32_t ts = (uint32_t)t;
    buf[pos++] = (uint8_t)(ts & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 8) & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 16) & 0xFF);
    buf[pos++] = (uint8_t)((ts >> 24) & 0xFF);

    /* 28: volume */
    buf[pos++] = 65;

    /* 29: display_mode */
    buf[pos++] = 0;

    /* 30: ambient_light_pct */
    buf[pos++] = (uint8_t)(60 + (int)(20.0f * sinf(t * 0.3f)));

    /* 31: current_gear */
    buf[pos++] = 3;

    /* 32: fuel_consumed_ml (uint64) */
    uint64_t fml = (uint64_t)(t * 900.0f);
    for (int i = 0; i < 8; i++) buf[pos++] = (uint8_t)((fml >> (i * 8)) & 0xFF);

    /* 33: distance_m (uint64) */
    uint64_t dm = (uint64_t)(t * 22.0f);
    for (int i = 0; i < 8; i++) buf[pos++] = (uint8_t)((dm >> (i * 8)) & 0xFF);

    *out_len = pos;
}

/* ------------------------------------------------------------------------- */
/*  Задачи                                                                   */
/* ------------------------------------------------------------------------- */

static void synth_task(void *arg)
{
    (void)arg;
    uint8_t pkt[HUD_PROTO_PKT_MAX];
    hud_telemetry_t t;
    hud_telemetry_reset(&t);

    int64_t t0 = esp_timer_get_time();
    TickType_t last = xTaskGetTickCount();

    ESP_LOGI(TAG, "SYNTH: генерирую ОБА потока (шлюз 4 Гц + мозг 10 Гц)");

    /* Мозг 10 Гц (100 мс), шлюз 4 Гц (250 мс) — как в жизни. */
    const int tick_ms = 100;
    int64_t last_brain_us = 0;
    int64_t last_gw_us = 0;

    while (s_running) {
        int64_t now_us = esp_timer_get_time();
        float sec = (float)((now_us - t0) / 1000000.0);
        int len = 0;

        /* --- мозг: 10 Гц --- */
        if (now_us - last_brain_us >= 100000) {
            last_brain_us = now_us;
            synth_build_brain(pkt, &len, sec);
            hud_parse_result_t r = hud_proto_parse(pkt, len, &t);
            if (r == HUD_PARSE_OK) {
                publish(&t);
            } else {
                ESP_LOGW(TAG, "SYNTH brain parse: %s", hud_parse_result_name(r));
                publish_error();
            }
        }

        /* --- шлюз: 4 Гц --- */
        if (now_us - last_gw_us >= 250000) {
            last_gw_us = now_us;
            synth_build_gateway(pkt, &len, sec);
            hud_parse_result_t r = hud_proto_parse(pkt, len, &t);
            if (r == HUD_PARSE_OK) {
                publish(&t);
            } else {
                ESP_LOGW(TAG, "SYNTH gateway parse: %s", hud_parse_result_name(r));
                publish_error();
            }
        }

        vTaskDelayUntil(&last, pdMS_TO_TICKS(tick_ms));
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static void udp_task(void *arg)
{
    (void)arg;
    uint8_t buf[HUD_PROTO_PKT_MAX];
    hud_telemetry_t t;
    hud_telemetry_reset(&t);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "UDP: socket failed errno=%d", errno);
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(UDP_PORT);

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "UDP: bind :%d failed errno=%d", UDP_PORT, errno);
        close(sock);
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    ESP_LOGI(TAG, "UDP: слушаю :%d", UDP_PORT);

    while (s_running) {
        int len = recv(sock, buf, sizeof(buf), 0);
        if (len <= 0) {
            continue;  /* таймаут */
        }

        hud_parse_result_t r = hud_proto_parse(buf, len, &t);
        if (r == HUD_PARSE_OK) {
            publish(&t);
        } else if (r != HUD_PARSE_NOT_MAGIC) {
            ESP_LOGW(TAG, "UDP: parse %s (len=%d)", hud_parse_result_name(r), len);
            publish_error();
        }
    }

    close(sock);
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t data_source_start(data_source_mode_t mode)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_task != NULL) {
        data_source_stop();
    }

    s_mode = mode;
    s_running = true;

    TaskFunction_t fn = (mode == DATA_SOURCE_UDP) ? udp_task : synth_task;
    const char *name = (mode == DATA_SOURCE_UDP) ? "ds_udp" : "ds_synth";

    if (xTaskCreatePinnedToCore(fn, name, TASK_STACK, NULL, 4, &s_task, 1) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "источник: %s", (mode == DATA_SOURCE_UDP) ? "UDP :5000" : "внутренний генератор");
    return ESP_OK;
}

void data_source_stop(void)
{
    s_running = false;
    for (int i = 0; i < 30 && s_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_task = NULL;
}

data_source_mode_t data_source_get_mode(void)
{
    return s_mode;
}

bool data_source_get(hud_telemetry_t *out)
{
    if (out == NULL || s_lock == NULL) {
        return false;
    }
    bool have = false;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (s_have_data) {
            *out = s_latest;
            have = true;
        }
        xSemaphoreGive(s_lock);
    }
    return have;
}

uint32_t data_source_get_packet_count(void)
{
    if (s_lock == NULL) return 0;
    uint32_t n = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        n = s_packets;
        xSemaphoreGive(s_lock);
    }
    return n;
}

uint32_t data_source_get_parse_errors(void)
{
    if (s_lock == NULL) return 0;
    uint32_t n = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        n = s_errors;
        xSemaphoreGive(s_lock);
    }
    return n;
}

bool data_source_brain_seen(void)
{
    bool v = false;
    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        v = s_brain_seen;
        xSemaphoreGive(s_lock);
    }
    return v;
}

uint32_t data_source_get_brain_age_ms(void)
{
    int64_t last = 0;
    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        last = s_brain_seen ? s_brain_last_us : 0;
        xSemaphoreGive(s_lock);
    }
    if (last == 0) return 0xFFFFFFFF;
    return (uint32_t)((esp_timer_get_time() - last) / 1000LL);
}

uint32_t data_source_get_age_ms(void)
{
    if (s_lock == NULL) return 0xFFFFFFFF;
    int64_t last = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        last = s_last_us;
        xSemaphoreGive(s_lock);
    }
    if (last == 0) {
        return 0xFFFFFFFF;
    }
    return (uint32_t)((esp_timer_get_time() - last) / 1000);
}
