/*
 * ntp_sync — реализация. См. ntp_sync.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ntp_sync.h"

#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_sntp.h"

#include "rtc_driver.h"

static const char *TAG = "NTP";

#define NTP_SERVER  "pool.ntp.org"

static volatile bool s_synced = false;
static bool s_initialized = false;

static void on_sync(struct timeval *tv)
{
    s_synced = true;
    ESP_LOGI(TAG, "время получено от NTP");

    /* Сразу пишем в RTC: следующий старт будет мгновенным. */
    time_t now = tv->tv_sec;
    struct tm lt;
    localtime_r(&now, &lt);

    rtc_time_t rt = {
        .valid = true,
        .year  = lt.tm_year + 1900,
        .mon   = lt.tm_mon + 1,
        .day   = lt.tm_mday,
        .hour  = lt.tm_hour,
        .min   = lt.tm_min,
        .sec   = lt.tm_sec,
    };
    esp_err_t err = rtc_write(&rt);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "не удалось записать время в RTC: %s", esp_err_to_name(err));
    }
}

esp_err_t ntp_sync_now(uint32_t timeout_ms)
{
    if (!s_initialized) {
        s_initialized = true;
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, NTP_SERVER);
        sntp_set_time_sync_notification_cb(on_sync);
        esp_sntp_init();
        ESP_LOGI(TAG, "SNTP запущен, сервер %s", NTP_SERVER);
    } else {
        s_synced = false;
        sntp_restart();
    }

    s_synced = false;
    ESP_LOGI(TAG, "ждём синхронизации, до %lu мс", (unsigned long)timeout_ms);

    TickType_t start = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(timeout_ms);

    while (!s_synced) {
        if ((xTaskGetTickCount() - start) >= limit) {
            ESP_LOGW(TAG, "таймаут NTP — время не получено");
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    return ESP_OK;
}

bool ntp_sync_done(void)
{
    return s_synced;
}
