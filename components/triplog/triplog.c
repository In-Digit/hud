/*
 * triplog — реализация. См. triplog.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "triplog.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "TRIP";

#define TASK_STACK   6144
#define TASK_PRIO    2
#define FLUSH_EVERY  10      /* сбрасывать на карту раз в 10 секунд */

/* Часовой пояс (Москва), как в fatigue. */
#define TZ_OFFSET_H  3

static SemaphoreHandle_t s_lock = NULL;
static triplog_sample_t  s_sample;
static bool              s_have_sample = false;

static char      s_event[128];
static bool      s_event_pending = false;

static FILE     *s_f = NULL;
static bool      s_recording = false;
static volatile bool s_paused = false;   /* сервисный режим: карту не трогаем */
static bool      s_sd_ok = true;
static uint32_t  s_rows = 0;
static int       s_flush_cnt = 0;
static int64_t   s_engine_off_start = 0;   /* мкс, 0 = мотор работает */
static uint32_t  s_trip_seq = 0;            /* сквозной счётчик поездок (NVS) */
static int64_t   s_last_row_us = 0;

/* ------------------------------------------------------------------------- */
/*  Время                                                                     */
/* ------------------------------------------------------------------------- */

static void local_stamp(char *date, size_t dlen, char *clock, size_t clen)
{
    time_t now = time(NULL);
    struct tm t;
    /* Локальное московское = UTC + 3. */
    time_t local = now + TZ_OFFSET_H * 3600;
    gmtime_r(&local, &t);

    if (date) {
        snprintf(date, dlen, "%04d%02d%02d",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    }
    if (clock) {
        snprintf(clock, clen, "%02d:%02d:%02d",
                 t.tm_hour, t.tm_min, t.tm_sec);
    }
}

/* ------------------------------------------------------------------------- */
/*  Ротация: не даём карте зарасти                                            */
/* ------------------------------------------------------------------------- */

static void rotate_if_needed(void)
{
    DIR *d = opendir(TRIPLOG_DIR);
    if (d == NULL) {
        return;
    }

    int count = 0;
    char oldest[300] = "";
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        count++;
        /* Имена — по времени, поэтому лексикографически старейшее первое. */
        if (oldest[0] == 0 || strcmp(e->d_name, oldest) < 0) {
            snprintf(oldest, sizeof(oldest), "%s", e->d_name);
        }
    }
    closedir(d);

    if (count >= TRIPLOG_MAX_FILES && oldest[0] != 0) {
        char path[340];
        snprintf(path, sizeof(path), TRIPLOG_DIR "/%s", oldest);
        if (remove(path) == 0) {
            ESP_LOGI(TAG, "ротация: удалён старый %s", oldest);
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Запись                                                                    */
/* ------------------------------------------------------------------------- */

static bool open_trip(void)
{
    struct stat st;
    if (stat(TRIPLOG_DIR, &st) != 0) {
        if (mkdir(TRIPLOG_DIR, 0777) != 0) {
            ESP_LOGW(TAG, "не создать %s — карта есть?", TRIPLOG_DIR);
            return false;
        }
    }

    rotate_if_needed();

    time_t local = time(NULL) + TZ_OFFSET_H * 3600;
    struct tm t;
    gmtime_r(&local, &t);

    char path[128];
    snprintf(path, sizeof(path), TRIPLOG_DIR "/TRIP%04lu.CSV",
             (unsigned long)s_trip_seq);

    s_f = fopen(path, "w");
    if (s_f == NULL) {
        ESP_LOGW(TAG, "не открыть %s", path);
        return false;
    }

    /* Время ВНУТРИ файла (имя больше дату не несёт): строка-заголовок. */
    fprintf(s_f,
            "# TRIP%04lu.START=%04d-%02d-%02d %02d:%02d:%02d\n",
            (unsigned long)s_trip_seq,
            t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
            t.tm_hour, t.tm_min, t.tm_sec);

    /* Заголовок: kind, чтобы данные и события читались одинаково. */
    fprintf(s_f,
            "время;kind;скорость;обороты;ож;за_бортом;напряжение;"
            "топливо;л_ч;л_100;одометр;режим;примечание\n");
    fflush(s_f);

    /* Инкремент и сохранение счётчика — сразу, чтобы не потерять. */
    s_trip_seq++;
    nvs_handle_t nh;
    if (nvs_open("hud", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_u32(nh, "trip_seq", s_trip_seq);
        nvs_commit(nh);
        nvs_close(nh);
    }

    s_rows = 0;
    s_flush_cnt = 0;
    s_recording = true;
    ESP_LOGI(TAG, "поездка начата: %s", path);
    return true;
}

static void close_trip(void)
{
    if (s_f != NULL) {
        fflush(s_f);
        fclose(s_f);
        s_f = NULL;
    }
    if (s_recording) {
        ESP_LOGI(TAG, "поездка закрыта, строк: %lu", (unsigned long)s_rows);
    }
    s_recording = false;
    s_rows = 0;
}

static void write_row(const triplog_sample_t *s)
{
    char date[16], clock[16];
    local_stamp(date, sizeof(date), clock, sizeof(clock));

    fprintf(s_f, "%s;DATA;%d;%d;%d;%d;%.1f;%.1f;%.1f;%.1f;%lu;%u;\n",
            clock,
            s->speed, s->rpm, s->coolant_c, s->outside_c,
            s->voltage, s->fuel_l, s->lph, s->l100,
            (unsigned long)s->odo_km, (unsigned)s->mode);
    s_rows++;
}

static void write_event(const char *text)
{
    char date[16], clock[16];
    local_stamp(date, sizeof(date), clock, sizeof(clock));

    fprintf(s_f, "%s;EVENT;;;;;;;;;;;%s\n", clock, text);
    fflush(s_f);
    s_rows++;
}

/* ------------------------------------------------------------------------- */
/*  Задача                                                                    */
/* ------------------------------------------------------------------------- */

static void triplog_task(void *arg)
{
    (void)arg;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(200));

        /* В сервисном режиме (FTP) карта занята — ничего не пишем. */
        if (s_paused) {
            continue;
        }

        triplog_sample_t s;
        bool have = false;
        bool ev = false;
        char evtext[128];

        if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
            s = s_sample;
            have = s_have_sample;
            if (s_event_pending) {
                ev = true;
                snprintf(evtext, sizeof(evtext), "%s", s_event);
                s_event_pending = false;
            }
            xSemaphoreGive(s_lock);
        }

        if (!have) {
            continue;
        }

        /* ---- Границы поездки ---- */
        if (!s.engine && s_recording) {
            if (s_engine_off_start == 0) {
                s_engine_off_start = esp_timer_get_time();
            }
            int64_t off_s = (esp_timer_get_time() - s_engine_off_start) / 1000000LL;
            if (off_s > (int64_t)TRIPLOG_STOP_MINUTES * 60) {
                close_trip();
                s_engine_off_start = 0;
                continue;
            }
        } else if (s.engine) {
            s_engine_off_start = 0;
        }

        if (!s_recording) {
            if (!s.engine) {
                continue;   /* мотор молчит — поездку не начинаем */
            }
            if (!s_sd_ok) {
                continue;
            }
            if (!open_trip()) {
                s_sd_ok = false;   /* недёргаем карту каждый тик */
                continue;
            }
            s_last_row_us = 0;
        }

        /* ---- Строка раз в секунду ---- */
        int64_t now = esp_timer_get_time();
        if (now - s_last_row_us >= 1000000LL) {
            s_last_row_us = now;
            write_row(&s);

            if (++s_flush_cnt >= FLUSH_EVERY) {
                s_flush_cnt = 0;
                fflush(s_f);
            }
        }

        /* ---- Событие ---- */
        if (ev) {
            write_event(evtext);
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Публичное                                                                */
/* ------------------------------------------------------------------------- */

esp_err_t triplog_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Счётчик поездок — сквозной, в NVS. При первом запуске = 1. */
    nvs_handle_t h;
    if (nvs_open("hud", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "trip_seq", &s_trip_seq);
        nvs_close(h);
    }
    if (s_trip_seq == 0) {
        s_trip_seq = 1;
    }

    if (xTaskCreate(triplog_task, "triplog", TASK_STACK, NULL,
                    TASK_PRIO, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "лог поездок готов (%s), счётчик=%lu",
             TRIPLOG_DIR, (unsigned long)s_trip_seq);
    return ESP_OK;
}

void triplog_feed(const triplog_sample_t *s)
{
    if (s == NULL || s_lock == NULL) {
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        s_sample = *s;
        s_have_sample = true;
        xSemaphoreGive(s_lock);
    }
}

void triplog_event(const char *text)
{
    if (text == NULL || s_lock == NULL) {
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        snprintf(s_event, sizeof(s_event), "%s", text);
        s_event_pending = true;
        xSemaphoreGive(s_lock);
    }
}

bool triplog_is_recording(void) { return s_recording; }

void triplog_set_paused(bool paused)
{
    s_paused = paused;
    ESP_LOGI(TAG, "лог поездок %s (сервисный режим)",
             paused ? "приостановлен" : "возобновлён");
}
uint32_t triplog_rows(void) { return s_rows; }
