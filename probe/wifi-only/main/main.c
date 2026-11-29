/*
 * Зонд: ТОЛЬКО Wi-Fi через esp_hosted. Ничего больше.
 *
 * Цель — выяснить, падает ли hosted сам по себе, или ему мешает
 * наш проект (LVGL, буферы, задачи). Здесь нет ни дисплея, ни BSP.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_private/startup_internal.h"
#include "nvs_flash.h"

static const char *TAG = "PROBE";

#define PROBE_SSID "Tri-AL"
#define PROBE_PASS "Aq1Sw2De3Fr4"

#define WIFI_CONNECTED_BIT BIT0
static EventGroupHandle_t s_events;

/* ------------------------------------------------------------------------- */
/*  Снимок памяти в разные моменты                                           */
/* ------------------------------------------------------------------------- */

static void dump_heap(const char *when)
{
    size_t int_free     = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t int_largest  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t dma_free     = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    size_t dma_largest  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    size_t dma8_free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    size_t dma8_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    size_t ps_free      = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    ESP_LOGI(TAG, "--- HEAP @ %s ---", when);
    ESP_LOGI(TAG, "  INTERNAL      free=%6u largest=%6u", (unsigned)int_free, (unsigned)int_largest);
    ESP_LOGI(TAG, "  INT|DMA       free=%6u largest=%6u", (unsigned)dma_free, (unsigned)dma_largest);
    ESP_LOGI(TAG, "  INT|DMA|8BIT  free=%6u largest=%6u", (unsigned)dma8_free, (unsigned)dma8_largest);
    ESP_LOGI(TAG, "  SPIRAM        free=%6u", (unsigned)ps_free);
}

/* Выполняется ПОСЛЕ heap(100) и psram(103), но ДО конструкторов (hosted). */
/* ВРЕМЕННО ОТКЛЮЧЕНО для изоляции причины зависания
ESP_SYSTEM_INIT_FN(probe_preflight, CORE, BIT(0), 110)
{
    dump_heap("preflight (до hosted)");
    return ESP_OK;
}
*/

/* ------------------------------------------------------------------------- */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "STA_START -> connect");
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "DISCONNECTED -> retry in 3s");
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "GOT IP: " IPSTR, IP2STR(&e->ip_info.ip));
        xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "############ WIFI PROBE START ############");

    dump_heap("app_main entry");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "nvs ok");

    s_events = xEventGroupCreate();

    ESP_LOGI(TAG, "netif init...");
    ESP_ERROR_CHECK(esp_netif_init());

    ESP_LOGI(TAG, "event loop...");
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    ESP_LOGI(TAG, "default wifi sta...");
    esp_netif_create_default_wifi_sta();

    ESP_LOGI(TAG, "esp_wifi_init... (тут hosted и должен работать)");
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init FAILED: %s", esp_err_to_name(ret));
        while (1) { vTaskDelay(pdMS_TO_TICKS(5000)); }
    }
    ESP_LOGI(TAG, "esp_wifi_init OK");

    dump_heap("после esp_wifi_init");

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));

    wifi_config_t wcfg = {0};
    snprintf((char *)wcfg.sta.ssid, sizeof(wcfg.sta.ssid), "%s", PROBE_SSID);
    snprintf((char *)wcfg.sta.password, sizeof(wcfg.sta.password), "%s", PROBE_PASS);
    wcfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wcfg));

    ESP_LOGI(TAG, "esp_wifi_start...");
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "esp_wifi_start OK, ждём IP");

    EventBits_t bits = xEventGroupWaitBits(s_events, WIFI_CONNECTED_BIT,
                                           pdFALSE, pdTRUE, pdMS_TO_TICKS(30000));
    if (bits & WIFI_CONNECTED_BIT) {
        dump_heap("подключено");
        ESP_LOGI(TAG, "############ CONNECTED ############");
    } else {
        ESP_LOGE(TAG, "############ TIMEOUT, нет IP ############");
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            ESP_LOGI(TAG, "alive: rssi=%d ch=%d, heap int=%u",
                     ap.rssi, ap.primary,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        } else {
            ESP_LOGW(TAG, "alive: нет данных об AP");
        }
    }
}
