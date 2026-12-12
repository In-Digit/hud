/*
 * backlight — реализация. См. backlight.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "backlight.h"

#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_adc/adc_oneshot.h"
#include "bsp/display.h"

#include "lvgl.h"
#include "drive_state.h"

static const char *TAG = "BACKLIGHT";

#define TASK_PERIOD_MS   200
#define SMOOTH_ALPHA     0.2f

static adc_oneshot_unit_handle_t s_adc = NULL;
static TaskHandle_t s_task = NULL;

static float   s_smooth        = 0.0f;
static int     s_raw           = 0;
static uint8_t s_current       = 0;
static uint8_t s_max_pct       = BL_ACTIVE_MAX;
static uint8_t s_min_pct       = BL_MIN;
static int     s_dark_raw      = 800;
static int     s_bright_raw    = 3000;
static bool    s_hud           = false;
static bool    s_off           = false;
static bool    s_inited        = false;

/* Время последней активности (в мкс). */
static int64_t s_last_activity_us = 0;

static void apply(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if ((uint8_t)pct == s_current) {
        return;
    }
    s_current = (uint8_t)pct;
    bsp_display_brightness_set(pct);
}

void backlight_kick(void)
{
    s_last_activity_us = esp_timer_get_time();
    if (s_off) {
        s_off = false;
        ESP_LOGI(TAG, "пробуждение: подсветка включена");
    }
}

static uint8_t compute_auto_brightness(void)
{
    int dark = s_dark_raw;
    int bright = s_bright_raw;

    if (dark >= bright) {
        /* Пороги заданы неверно — считаем по полной шкале АЦП. */
        float norm = s_smooth / 4095.0f;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;
        return (uint8_t)(s_min_pct + (s_max_pct - s_min_pct) * sqrtf(norm));
    }

    if (s_smooth <= (float)dark) {
        return s_min_pct;
    }
    if (s_smooth >= (float)bright) {
        return s_max_pct;
    }

    float norm = (s_smooth - (float)dark) / (float)(bright - dark);
    /* Корень: восприятие яркости логарифмическое. */
    return (uint8_t)(s_min_pct + (s_max_pct - s_min_pct) * sqrtf(norm));
}

static void backlight_task(void *arg)
{
    (void)arg;
    int64_t last_log = 0;
    uint8_t last_target = 255;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_MS));

        /* ---- Чтение датчика ---- */
        int raw = 0;
        if (s_adc != NULL && adc_oneshot_read(s_adc, BACKLIGHT_ADC_CHANNEL, &raw) == ESP_OK) {
            s_raw = raw;
            s_smooth = s_smooth + SMOOTH_ALPHA * ((float)raw - s_smooth);
        }

        /* ---- Активность ----
         * Касание отслеживает LVGL, мотор — drive_state.
         * Обороты > 750: чуть выше нашего порога «мотор работает» (650),
         * чтобы не будить экран на самом краю.
         */
        bool engine = drive_state_engine_running() && (drive_state_rpm() > 750);
        uint32_t inactive_ms = lv_display_get_inactive_time(NULL);
        if (engine) {
            s_last_activity_us = esp_timer_get_time();
        }

        /* ---- Таймаут ---- */
        int64_t idle_us = esp_timer_get_time() - s_last_activity_us;
        if (inactive_ms * 1000LL < idle_us) {
            /* LVGL видел ввод позже — берём его. */
            idle_us = (int64_t)inactive_ms * 1000LL;
        }

        int target;
        if (idle_us >= (int64_t)(BL_TIMEOUT_DIM_MS + BL_TIMEOUT_OFF_MS) * 1000LL) {
            target = 0;
            if (!s_off) {
                s_off = true;
                ESP_LOGI(TAG, "таймаут: подсветка погашена");
            }
        } else if (idle_us >= (int64_t)BL_TIMEOUT_DIM_MS * 1000LL) {
            target = (BL_DIM < s_max_pct) ? BL_DIM : s_max_pct;
        } else {
            s_off = false;
            if (s_hud) {
                target = BL_HUD_FIXED;
            } else {
                target = compute_auto_brightness();
            }
        }

        apply(target);

        /* ---- Диагностика ----
         * Раз в 30 сек, и ОБЯЗАТЕЛЬНО при смене яркости — чтобы поймать
         * момент, когда экран должен был погаснуть, а вместо этого
         * загорелся. Пишем всё, что влияет на решение. */
        int64_t now = esp_timer_get_time();
        if ((now - last_log) > 30LL * 1000000LL || (uint8_t)target != last_target) {
            last_log = now;
            last_target = (uint8_t)target;
            ESP_LOGI(TAG,
                     "датчик=%d яркость=%u%% hud=%d | idle=%.0fс inactive=%.0fс "
                     "engine=%d rpm=%d | target=%d off=%d",
                     s_raw, s_current, (int)s_hud,
                     (double)idle_us / 1e6, (double)inactive_ms / 1000.0,
                     (int)engine, (int)drive_state_rpm(),
                     target, (int)s_off);
        }
    }
}

esp_err_t backlight_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BACKLIGHT_ADC_UNIT,
        .clk_src = ADC_DIGI_CLK_SRC_DEFAULT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "АЦП не поднялся: %s (автояркость не будет)",
                 esp_err_to_name(err));
        s_adc = NULL;
    } else {
        adc_oneshot_chan_cfg_t ch_cfg = {
            .bitwidth = ADC_BITWIDTH_DEFAULT,
            .atten = ADC_ATTEN_DB_12,
        };
        err = adc_oneshot_config_channel(s_adc, BACKLIGHT_ADC_CHANNEL, &ch_cfg);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "канал АЦП не настроен: %s", esp_err_to_name(err));
        } else {
            int first = 0;
            if (adc_oneshot_read(s_adc, BACKLIGHT_ADC_CHANNEL, &first) == ESP_OK) {
                s_smooth = (float)first;
            }
        }
    }

    s_last_activity_us = esp_timer_get_time();
    s_current = 0;

    if (xTaskCreate(backlight_task, "backlight", 4096, NULL, 2, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "задача не создана");
        return ESP_ERR_NO_MEM;
    }

    s_inited = true;
    ESP_LOGI(TAG, "готов: датчик на ADC1_CH4 (GPIO20), пороги %d..%d",
             s_dark_raw, s_bright_raw);
    return ESP_OK;
}

void backlight_set_hud(bool hud)
{
    if (s_hud != hud) {
        s_hud = hud;
        ESP_LOGI(TAG, "режим: %s", hud ? "HUD (100%)" : "обычный (авто)");
    }
}

void backlight_set_limits(uint8_t max_pct, uint8_t min_pct)
{
    if (max_pct > 100) max_pct = 100;
    if (min_pct > max_pct) min_pct = max_pct;
    s_max_pct = max_pct;
    s_min_pct = min_pct;
}

void backlight_set_thresholds(int dark_raw, int bright_raw)
{
    s_dark_raw = dark_raw;
    s_bright_raw = bright_raw;
    ESP_LOGI(TAG, "пороги датчика: тёмно< %d, светло> %d", dark_raw, bright_raw);
}

uint8_t backlight_get(void) { return s_current; }
int backlight_get_raw(void) { return s_raw; }
bool backlight_is_off(void) { return s_off; }
