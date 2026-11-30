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
#include "esp_timer.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>

#include "rtc_driver.h"

static const char *TAG = "NTP";

/* Серверы времени. pool.ntp.org в РФ часто резолвится, но UDP/123
 * не проходит — отсюда таймауты. Российские серверы ВНИИФТРИ
 * (государственная служба времени) доступны стабильно.
 * Порядок: сначала свои, pool.ntp.org как резерв.
 */
#define NTP_SERVER_0  "ntp1.vniiftri.ru"
#define NTP_SERVER_1  "ntp2.vniiftri.ru"
#define NTP_SERVER_2  "pool.ntp.org"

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

/* Диагностика: прямой UDP-запрос к NTP-серверу.
 * Позволяет отличить "UDP не ходит" от "SNTP сломан".
 */
static bool ntp_udp_probe(const char *host, uint32_t timeout_ms)
{
    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(123);

    struct addrinfo hints = {0};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *res = NULL;

    if (getaddrinfo(host, NULL, &hints, &res) != 0 || res == NULL) {
        ESP_LOGW(TAG, "  %s: DNS не разрешился", host);
        if (res) freeaddrinfo(res);
        return false;
    }
    dst.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);

    char ipbuf[16];
    inet_ntoa_r(dst.sin_addr, ipbuf, sizeof(ipbuf));

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGW(TAG, "  %s: socket() errno=%d", host, errno);
        return false;
    }

    struct timeval tv = {
        .tv_sec  = timeout_ms / 1000,
        .tv_usec = (timeout_ms % 1000) * 1000,
    };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t pkt[48] = {0};
    pkt[0] = 0x1B;   /* LI=0, VN=4, Mode=3 (client) */

    int64_t t0 = esp_timer_get_time();
    int sent = sendto(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0) {
        ESP_LOGW(TAG, "  %s (%s): sendto errno=%d", host, ipbuf, errno);
        close(sock);
        return false;
    }

    uint8_t resp[48];
    int n = recv(sock, resp, sizeof(resp), 0);
    uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    close(sock);

    if (n < 48) {
        ESP_LOGW(TAG, "  %s (%s): нет ответа за %lu мс", host, ipbuf, (unsigned long)ms);
        return false;
    }

    ESP_LOGI(TAG, "  %s (%s): ответ за %lu мс", host, ipbuf, (unsigned long)ms);
    return true;
}

esp_err_t ntp_sync_now(uint32_t timeout_ms)
{
    /* Сначала прямой UDP-запрос: если не проходит — SNTP бесполезен,
     * и мы это увидим сразу, а не через 20 сек таймаута. */
    ESP_LOGI(TAG, "проверка UDP/123:");
    bool any_ok = false;
    if (ntp_udp_probe(NTP_SERVER_0, 3000)) any_ok = true;
    if (!any_ok && ntp_udp_probe(NTP_SERVER_1, 3000)) any_ok = true;
    if (!any_ok && ntp_udp_probe(NTP_SERVER_2, 3000)) any_ok = true;

    if (!any_ok) {
        ESP_LOGE(TAG, "ни один NTP-сервер не ответил по UDP — время не получить");
        return ESP_ERR_TIMEOUT;
    }

    if (!s_initialized) {
        s_initialized = true;
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, NTP_SERVER_0);
        esp_sntp_setservername(1, NTP_SERVER_1);
        esp_sntp_setservername(2, NTP_SERVER_2);
        sntp_set_time_sync_notification_cb(on_sync);
        esp_sntp_init();
        ESP_LOGI(TAG, "SNTP запущен: %s, %s, %s",
                 NTP_SERVER_0, NTP_SERVER_1, NTP_SERVER_2);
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
