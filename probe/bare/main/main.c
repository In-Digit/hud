/*
 * Голый зонд: НИЧЕГО кроме лога. Ни Wi-Fi, ни дисплея, ни LVGL.
 *
 * Цель — проверить, доходит ли IDF 5.5 до app_main на этом железе
 * с нашим PSRAM. Если здесь зависнет на PSRAM-тесте — проблема
 * в связке IDF 5.5 + эта плата, а не в Wi-Fi.
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "BARE";

void app_main(void)
{
    ESP_LOGI(TAG, "################################");
    ESP_LOGI(TAG, "### BARE PROBE — app_main ДОСТИГНУТ");
    ESP_LOGI(TAG, "################################");
    ESP_LOGI(TAG, "heap internal = %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "psram total   = %u", (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    ESP_LOGI(TAG, "psram free    = %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    int n = 0;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG, "alive %d, heap int=%u", ++n,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
}
