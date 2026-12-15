/*
 * logger — реализация. См. logger.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "logger.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "LOGFS";

#define LOG_DIR          "/sdcard/logs"
#define LOG_FILE         "/sdcard/logs/hud.log"
#define LOG_FILE_OLD     "/sdcard/logs/hud.old.log"
#define LOG_MAX_BYTES    (2 * 1024 * 1024)   /* 2 МБ — потом ротация */

#define RING_SIZE        16384
#define FLUSH_PERIOD_MS  1000

static char               s_ring[RING_SIZE];
static size_t             s_head = 0;     /* куда писать */
static size_t             s_tail = 0;     /* откуда читать */
static SemaphoreHandle_t  s_mutex = NULL;
static bool               s_sd_ready = false;
static bool               s_running = false;
static volatile bool      s_paused  = false;   /* сервисный режим: карту не трогаем */
static vprintf_like_t     s_orig_vprintf = NULL;
static uint32_t           s_dropped = 0;

/* ------------------------------------------------------------------------- */
/*  Кольцевой буфер                                                          */
/* ------------------------------------------------------------------------- */

static void ring_push(const char *s, size_t len)
{
    if (s_mutex == NULL) {
        return;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;   /* не блокируем логгера — лучше потерять строку */
    }

    for (size_t i = 0; i < len; i++) {
        size_t next = (s_head + 1) % RING_SIZE;
        if (next == s_tail) {
            /* Буфер полон: сдвигаем хвост, теряя самое старое. */
            s_tail = (s_tail + 1) % RING_SIZE;
            s_dropped++;
        }
        s_ring[s_head] = s[i];
        s_head = next;
    }

    xSemaphoreGive(s_mutex);
}

static size_t ring_pop(char *dst, size_t max)
{
    size_t n = 0;
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return 0;
    }
    while (s_tail != s_head && n < max) {
        dst[n++] = s_ring[s_tail];
        s_tail = (s_tail + 1) % RING_SIZE;
    }
    xSemaphoreGive(s_mutex);
    return n;
}

/* ------------------------------------------------------------------------- */
/*  Перехват лога                                                            */
/* ------------------------------------------------------------------------- */

static int log_hook(const char *fmt, va_list args)
{
    char buf[256];

    /* 1. Форматируем копию (va_list расходуется один раз). */
    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);

    /* 2. Отдаём в штатный вывод (UART), чтобы работал монитор. */
    int ret = 0;
    if (s_orig_vprintf) {
        ret = s_orig_vprintf(fmt, args);
    }

    /* 3. Кладём в буфер для карты. */
    if (n > 0 && s_sd_ready) {
        size_t len = (size_t)n;
        if (len >= sizeof(buf)) {
            len = sizeof(buf) - 1;   /* обрезали — так и запишем */
        }
        ring_push(buf, len);
    }

    return ret;
}

/* ------------------------------------------------------------------------- */
/*  Сброс на карту                                                           */
/* ------------------------------------------------------------------------- */

static long file_size(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    return (long)st.st_size;
}

static void rotate_if_needed(void)
{
    long sz = file_size(LOG_FILE);
    if (sz < 0 || sz < LOG_MAX_BYTES) {
        return;
    }
    remove(LOG_FILE_OLD);
    if (rename(LOG_FILE, LOG_FILE_OLD) != 0) {
        remove(LOG_FILE);   /* не смогли переименовать — начинаем заново */
    }
}

long logger_file_size(void)
{
    return file_size(LOG_FILE);
}

esp_err_t logger_clear(void)
{
    if (!s_sd_ready) {
        ESP_LOGW(TAG, "сброс лога: карты нет");
        return ESP_ERR_INVALID_STATE;
    }

    /* Сначала чистим кольцевой буфер: иначе задача сброса тут же
     * запишет накопленное обратно в файл. */
    if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        s_head = 0;
        s_tail = 0;
        s_dropped = 0;
        xSemaphoreGive(s_mutex);
    }

    long before = file_size(LOG_FILE);
    remove(LOG_FILE_OLD);
    remove(LOG_FILE);

    ESP_LOGW(TAG, "лог сброшен (было %ld байт)", before);
    return ESP_OK;
}

void logger_set_paused(bool paused)
{
    s_paused = paused;
    if (paused) {
        ESP_LOGI(TAG, "лог на карту приостановлен (сервисный режим)");
    } else {
        ESP_LOGI(TAG, "лог на карту возобновлён");
    }
}

void logger_flush(void)
{
    if (!s_sd_ready || s_paused) {
        return;
    }

    char chunk[1024];
    size_t n = ring_pop(chunk, sizeof(chunk));
    if (n == 0) {
        return;
    }

    rotate_if_needed();

    /* Открываем/закрываем каждый раз: карту могут вынуть в любой момент,
     * а держать дескриптор открытым через такое — источник зависаний. */
    FILE *f = fopen(LOG_FILE, "ab");
    if (f == NULL) {
        ESP_LOGW(TAG, "не открыть %s (errno=%d) — карта убрана?", LOG_FILE, errno);
        s_sd_ready = false;
        return;
    }
    fwrite(chunk, 1, n, f);
    fclose(f);
}

size_t logger_drain(uint32_t max_chunks)
{
    if (!s_sd_ready) {
        return 0;
    }

    /* Паузу НЕ снимаем: штатная задача сброса не должна лезть на карту
     * одновременно с нами (два fopen на один файл при FS_LOCK=0).
     * Пишем сами, по кускам, пока буфер не опустеет. */
    size_t total = 0;
    for (uint32_t i = 0; i < max_chunks; i++) {
        char chunk[1024];
        size_t n = ring_pop(chunk, sizeof(chunk));
        if (n == 0) {
            break;   /* буфер пуст — готово */
        }

        FILE *f = fopen(LOG_FILE, "ab");
        if (f == NULL) {
            ESP_LOGW(TAG, "drain: не открыть %s (errno=%d)", LOG_FILE, errno);
            return total;
        }
        fwrite(chunk, 1, n, f);
        fclose(f);
        total += n;
    }

    ESP_LOGI(TAG, "drain: слито %u байт на карту", (unsigned)total);
    return total;
}

static void flush_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();

    while (s_running) {
        /* В сервисном режиме (FTP) карта занята — не пишем. */
        if (!s_paused) {
            logger_flush();
        }
        if (s_dropped > 0) {
            /* Строки потеряны из-за переполнения — сообщаем в лог. */
            ESP_LOGW(TAG, "потеряно строк в буфере: %lu", (unsigned long)s_dropped);
            s_dropped = 0;
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(FLUSH_PERIOD_MS));
    }
    logger_flush();
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/*  Причина перезагрузки                                                     */
/* ------------------------------------------------------------------------- */

static const char *reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_UNKNOWN:   return "UNKNOWN";
    case ESP_RST_POWERON:   return "POWERON (подано питание)";
    case ESP_RST_EXT:       return "EXT (внешний сброс)";
    case ESP_RST_SW:        return "SW (программный сброс)";
    case ESP_RST_PANIC:     return "PANIC (падение прошивки!)";
    case ESP_RST_INT_WDT:   return "INT_WDT (watchdog прерываний!)";
    case ESP_RST_TASK_WDT:  return "TASK_WDT (watchdog задачи!)";
    case ESP_RST_WDT:       return "WDT (watchdog!)";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (просадка питания!)";
    case ESP_RST_SDIO:      return "SDIO";
    default:                return "?";
    }
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

bool logger_sd_ready(void)
{
    return s_sd_ready;
}

const char *logger_file_path(void)
{
    return s_sd_ready ? LOG_FILE : NULL;
}

esp_err_t logger_start(void)
{
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* ---- Монтируем карту ---- */
    esp_err_t err = bsp_sdcard_mount();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD не смонтирована: %s — лог только в UART", esp_err_to_name(err));
        s_sd_ready = false;
    } else {
        mkdir(LOG_DIR, 0775);   /* ошибка «уже есть» — норма */
        s_sd_ready = true;

        long sz = file_size(LOG_FILE);
        ESP_LOGI(TAG, "SD смонтирована, %s (%ld байт)", LOG_FILE, sz > 0 ? sz : 0);
    }

    /* ---- Подменяем вывод лога ---- */
    s_orig_vprintf = esp_log_set_vprintf(log_hook);

    /* ---- Причина перезагрузки — самое важное в этом файле ---- */
    esp_reset_reason_t rr = esp_reset_reason();
    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "НОВЫЙ ЗАПУСК. Причина: %s", reset_reason_str(rr));
    ESP_LOGI(TAG, "аптайм с прошлого запуска: недоступен без RTC-метки");
    ESP_LOGI(TAG, "==============================================");

    if (!s_sd_ready) {
        return ESP_OK;   /* работаем без карты */
    }

    s_running = true;
    if (xTaskCreate(flush_task, "log_flush", 4096, NULL, 1, NULL) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }

    logger_flush();   /* сразу сбросим шапку */
    return ESP_OK;
}
