/*
 * wifi_manager — реализация. См. wifi_manager.h
 *
 * Особенности платформы, которые здесь учтены:
 *   - esp_wifi_init() на P4 инициализирует esp_hosted и сбрасывает C6
 *     по GPIO54 с задержкой ~1500 мс. Поэтому init медленный — это норма.
 *   - Переподключение делается по таймеру, а не внутри обработчика события:
 *     обработчик крутится в event-loop задаче, и vTaskDelay там недопустим.
 *   - IP отдаётся копией, а не указателем на статический буфер
 *     (в старой реализации была гонка после отпускания мьютекса).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "wifi_manager.h"

#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_timer.h"

static const char *TAG = "WIFI";

#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1

/* Сколько подряд неудач считаем «сдались».
 * 300 попыток по 2 сек = 10 минут. Важно: шлюз машины может подниматься
 * ПОЗЖЕ модуля (питание подаётся одновременно), и сдаваться через 20 сек
 * означало бы «никогда не подключиться, если включился первым». */
#define MAX_CONNECT_RETRIES 300
/* Задержка перед переподключением (простая, без экспоненты — пока хватает). */
#define RECONNECT_DELAY_MS  2000

static EventGroupHandle_t s_events;
static SemaphoreHandle_t  s_lock;

static wifi_state_t s_state          = WIFI_STATE_OFF;
static char         s_ip[16]         = "0.0.0.0";
static char         s_ssid[33]       = "";
static int8_t       s_rssi           = 0;
static uint32_t     s_disconnects    = 0;
static int          s_retries        = 0;
static bool         s_initialized    = false;
static bool         s_reconnect_want = false;   /* хотим ли держать связь */
static esp_timer_handle_t s_reconnect_timer = NULL;

/* ------------------------------------------------------------------------- */
/*  Внутренние помощники                                                     */
/* ------------------------------------------------------------------------- */

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

static void set_state(wifi_state_t st, const char *why)
{
    lock();
    wifi_state_t prev = s_state;
    s_state = st;
    unlock();

    if (prev != st) {
        ESP_LOGI(TAG, "state: %s -> %s%s%s",
                 wifi_manager_state_name_of(prev), wifi_manager_state_name_of(st),
                 why ? " (" : "", why ? why : "");
    }
}

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    if (!s_reconnect_want) {
        return;
    }
    ESP_LOGI(TAG, "reconnect attempt...");
    set_state(WIFI_STATE_CONNECTING, "retry");
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(err));
    }
}

static void schedule_reconnect(void)
{
    if (!s_reconnect_want) {
        return;
    }
    if (s_reconnect_timer == NULL) {
        const esp_timer_create_args_t args = {
            .callback = reconnect_timer_cb,
            .name     = "wifi_reconnect",
        };
        esp_timer_create(&args, &s_reconnect_timer);
    }
    esp_timer_stop(s_reconnect_timer);
    esp_timer_start_once(s_reconnect_timer, (uint64_t)RECONNECT_DELAY_MS * 1000ULL);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "STA started");
        if (s_reconnect_want) {
            esp_wifi_connect();
        }
        return;
    }

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        ESP_LOGI(TAG, "STA connected to AP, waiting for IP...");
        return;
    }

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d =
            (const wifi_event_sta_disconnected_t *)data;

        lock();
        s_disconnects++;
        uint32_t n = s_disconnects;
        strcpy(s_ip, "0.0.0.0");
        s_rssi = 0;
        unlock();

        xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT);

        ESP_LOGW(TAG, "disconnected (reason=%d, total=%lu)",
                 d ? d->reason : -1, (unsigned long)n);

        if (!s_reconnect_want) {
            set_state(WIFI_STATE_DISCONNECTED, "manual");
            return;
        }

        lock();
        s_retries++;
        int retries = s_retries;
        unlock();

        if (retries > MAX_CONNECT_RETRIES) {
            ESP_LOGE(TAG, "giving up after %d attempts", retries);
            set_state(WIFI_STATE_FAILED, "max retries");
            return;
        }

        set_state(WIFI_STATE_DISCONNECTED, "will retry");
        schedule_reconnect();
        return;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;

    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;

        lock();
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_retries = 0;
        unlock();

        xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
        set_state(WIFI_STATE_CONNECTED, NULL);

        ESP_LOGI(TAG, "got IP: " IPSTR, IP2STR(&e->ip_info.ip));
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        ESP_LOGW(TAG, "lost IP");
        lock();
        strcpy(s_ip, "0.0.0.0");
        unlock();
        return;
    }
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t wifi_manager_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (s_events == NULL) {
        s_events = xEventGroupCreate();
    }

    set_state(WIFI_STATE_STARTING, "esp_hosted via SDIO");

    ESP_LOGI(TAG, "netif init");
    ESP_ERROR_CHECK(esp_netif_init());

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
        return err;
    }

    esp_netif_create_default_wifi_sta();

    ESP_LOGI(TAG, "esp_wifi_init (сброс C6 по GPIO54, ~1500 мс)...");
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init FAILED: %s", esp_err_to_name(err));
        set_state(WIFI_STATE_FAILED, "esp_wifi_init");
        return err;
    }
    ESP_LOGI(TAG, "esp_wifi_init ok — линк P4<->C6 поднят");

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &on_ip_event, NULL, NULL));

    s_initialized = true;
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password, uint32_t timeout_ms)
{
    if (!s_initialized) {
        esp_err_t err = wifi_manager_init();
        if (err != ESP_OK) {
            return err;
        }
    }
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t wcfg = {0};
    snprintf((char *)wcfg.sta.ssid, sizeof(wcfg.sta.ssid), "%s", ssid);
    snprintf((char *)wcfg.sta.password, sizeof(wcfg.sta.password), "%s", password);
    wcfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    lock();
    snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
    unlock();

    ESP_LOGI(TAG, "connecting to \"%s\"...", ssid);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wcfg));

    lock();
    s_reconnect_want = true;
    s_retries = 0;
    unlock();

    xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_WIFI_INIT_STATE) {
        ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
        return err;
    }

    set_state(WIFI_STATE_CONNECTING, "esp_wifi_connect");

    /* Если STA_START уже был, обработчик не позовёт connect — зовём сами. */
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(err));
    }

    EventBits_t bits = xEventGroupWaitBits(s_events, WIFI_CONNECTED_BIT,
                                           pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected");
        return ESP_OK;
    }

    ESP_LOGW(TAG, "connect timeout (%lu ms)", (unsigned long)timeout_ms);
    return ESP_ERR_TIMEOUT;
}

wifi_state_t wifi_manager_get_state(void)
{
    lock();
    wifi_state_t st = s_state;
    unlock();
    return st;
}

const char *wifi_manager_state_name_of(wifi_state_t st)
{
    switch (st) {
    case WIFI_STATE_OFF:          return "off";
    case WIFI_STATE_STARTING:     return "starting";
    case WIFI_STATE_CONNECTING:   return "connecting";
    case WIFI_STATE_CONNECTED:    return "connected";
    case WIFI_STATE_DISCONNECTED: return "disconnected";
    case WIFI_STATE_FAILED:       return "failed";
    default:                      return "?";
    }
}

const char *wifi_manager_state_name(void)
{
    return wifi_manager_state_name_of(wifi_manager_get_state());
}

void wifi_manager_get_ip(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    lock();
    snprintf(out, out_len, "%s", s_ip);
    unlock();
}

int8_t wifi_manager_get_rssi(void)
{
    if (wifi_manager_get_state() != WIFI_STATE_CONNECTED) {
        return 0;
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        lock();
        s_rssi = ap.rssi;
        unlock();
        return ap.rssi;
    }
    return 0;
}

esp_err_t wifi_manager_disconnect(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }

    /* Не переподключаться после ручного отключения. */
    lock();
    s_reconnect_want = false;
    unlock();

    if (s_reconnect_timer) {
        esp_timer_stop(s_reconnect_timer);
    }

    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
        ESP_LOGW(TAG, "disconnect: %s", esp_err_to_name(err));
    }

    lock();
    strcpy(s_ip, "0.0.0.0");
    s_rssi = 0;
    unlock();
    xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT);

    /* Дать стеку время реально отвалиться, иначе следующий connect
     * может упасть с ESP_ERR_WIFI_STATE. */
    vTaskDelay(pdMS_TO_TICKS(300));

    set_state(WIFI_STATE_DISCONNECTED, "manual");
    ESP_LOGI(TAG, "отключено вручную");
    return ESP_OK;
}

void wifi_manager_get_ssid(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    lock();
    snprintf(out, out_len, "%s", s_ssid);
    unlock();
}

uint32_t wifi_manager_get_disconnect_count(void)
{
    lock();
    uint32_t n = s_disconnects;
    unlock();
    return n;
}
