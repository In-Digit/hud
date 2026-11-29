/*
 * Fiona-HUD — этап 1: каркас.
 *
 * Задача этой прошивки ровно одна: доказать, что фундамент живой.
 *   - дисплей JD9165 (MIPI-DSI) инициализируется и светится;
 *   - подсветка управляется;
 *   - тач GT911 отвечает;
 *   - PSRAM на месте;
 *   - на экране видно, что это Fiona-HUD и какая версия.
 *
 * Никакой сети, никакого потока, никакого UI — только проверка основания.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "lvgl.h"
#include "esp_lcd_touch.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "bsp_board_extra.h"

static const char *TAG = "HUD";

#define HUD_VERSION "0.1.0-stage1"

/* Цвета: тёмный фон, чтобы не слепить на столе. */
#define COL_BG      0x000000
#define COL_TITLE   0x00C8FF
#define COL_TEXT    0x9AA7B4
#define COL_OK      0x00FF66
#define COL_WARN    0xFFAA00
#define COL_ERR     0xFF3344

/* ------------------------------------------------------------------------- */
/*  Экран статуса                                                            */
/* ------------------------------------------------------------------------- */

static lv_obj_t *s_lbl_title   = NULL;
static lv_obj_t *s_lbl_sub     = NULL;
static lv_obj_t *s_lbl_display = NULL;
static lv_obj_t *s_lbl_touch   = NULL;
static lv_obj_t *s_lbl_mem     = NULL;
static lv_obj_t *s_lbl_uptime  = NULL;

static lv_obj_t *make_row(lv_obj_t *parent, const char *name)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(row, 6, LV_PART_MAIN);

    lv_obj_t *left = lv_label_create(row);
    lv_label_set_text(left, name);
    lv_obj_set_style_text_color(left, lv_color_hex(COL_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_font(left, &lv_font_montserrat_20, LV_PART_MAIN);

    lv_obj_t *right = lv_label_create(row);
    lv_label_set_text(right, "—");
    lv_obj_set_style_text_color(right, lv_color_hex(COL_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_font(right, &lv_font_montserrat_20, LV_PART_MAIN);

    return right;
}

static void set_row(lv_obj_t *label, const char *text, uint32_t color)
{
    if (label == NULL) return;
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
}

static void build_status_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

    /* Колонка по центру */
    lv_obj_t *col = lv_obj_create(scr);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 720, LV_SIZE_CONTENT);
    lv_obj_center(col);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, LV_PART_MAIN);

    s_lbl_title = lv_label_create(col);
    lv_label_set_text(s_lbl_title, "FIONA HUD");
    lv_obj_set_style_text_color(s_lbl_title, lv_color_hex(COL_TITLE), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_lbl_title, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(s_lbl_title, 6, LV_PART_MAIN);

    s_lbl_sub = lv_label_create(col);
    lv_label_set_text(s_lbl_sub, "stage 1 — hardware bring-up");
    lv_obj_set_style_text_color(s_lbl_sub, lv_color_hex(COL_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_lbl_sub, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_lbl_sub, 18, LV_PART_MAIN);

    s_lbl_display = make_row(col, "display");
    s_lbl_touch   = make_row(col, "touch");
    s_lbl_mem     = make_row(col, "memory");
    s_lbl_uptime  = make_row(col, "uptime");
}

/* ------------------------------------------------------------------------- */
/*  Периодическое обновление                                                 */
/* ------------------------------------------------------------------------- */

static void tick_timer_cb(lv_timer_t *t)
{
    (void)t;

    char buf[96];

    /* Аптайм */
    uint32_t sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
             (unsigned long)(sec / 3600),
             (unsigned long)((sec / 60) % 60),
             (unsigned long)(sec % 60));
    set_row(s_lbl_uptime, buf, COL_TEXT);

    /* Память */
    size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t free_ps  = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    snprintf(buf, sizeof(buf), "int %uK / psram %uK",
             (unsigned)(free_int / 1024), (unsigned)(free_ps / 1024));
    set_row(s_lbl_mem, buf, COL_TEXT);
}

/* ------------------------------------------------------------------------- */
/*  Точка входа                                                              */
/* ------------------------------------------------------------------------- */

void app_main(void)
{
    /* =====================================================================
     * Диагностическая сборка: каждый шаг помечен в логе.
     * Если экран тёмный — лог скажет, на каком шаге умерли.
     * ===================================================================== */

    ESP_LOGI(TAG, "############################################");
    ESP_LOGI(TAG, "### Fiona-HUD %s boot", HUD_VERSION);
    ESP_LOGI(TAG, "############################################");

    /* ---- STAGE 0: кто мы и с чем пришли ---- */
    ESP_LOGI(TAG, "[0/7] heap: int=%u psram=%u total_psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));

    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        ESP_LOGE(TAG, "[0/7] PSRAM НЕ ИНИЦИАЛИЗИРОВАН — это и есть причина");
    }

    /* ---- STAGE 1: NVS ---- */
    ESP_LOGI(TAG, "[1/7] NVS init...");
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "[1/7] NVS needs erase");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "[1/7] NVS ok");

    /* ---- STAGE 2: подсветка ДО дисплея ----
     * Намеренно рано: если после этого экран засветится белым/серым,
     * значит подсветка жива, а проблема в инициализации панели.
     * Если останется тёмным — проблема в подсветке или раньше.
     *
     * ВАЖНО: bsp_display_backlight_on() сама по себе не работает до
     * bsp_display_new() — LEDC-таймер настраивается внутри него.
     * Поэтому сначала bsp_display_brightness_init() явно.
     */
    ESP_LOGI(TAG, "[2/7] backlight early-on (диагностика)...");
    esp_err_t bl_init = bsp_display_brightness_init();
    ESP_LOGI(TAG, "[2/7] brightness_init: %s", esp_err_to_name(bl_init));
    esp_err_t bl = bsp_display_brightness_set(100);
    ESP_LOGI(TAG, "[2/7] brightness_set(100): %s", esp_err_to_name(bl));
    if (bl != ESP_OK) {
        ESP_LOGE(TAG, "[2/7] ПОДСВЕТКА НЕ ВКЛЮЧИЛАСЬ");
    }

    /* ---- STAGE 3: аудиокодек (не критичен) ---- */
    ESP_LOGI(TAG, "[3/7] audio codec init...");
    esp_err_t codec_ret = bsp_extra_codec_init();
    if (codec_ret != ESP_OK) {
        ESP_LOGW(TAG, "[3/7] codec failed: %s (не критично)", esp_err_to_name(codec_ret));
    } else {
        ESP_LOGI(TAG, "[3/7] codec ok");
    }

    /* ---- STAGE 4: дисплей + LVGL ---- */
    ESP_LOGI(TAG, "[4/7] display start...");

    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    lvgl_cfg.task_stack = 10240;

    bsp_display_cfg_t disp_cfg = {
        .lvgl_port_cfg = lvgl_cfg,
        .buffer_size   = BSP_LCD_H_RES * BSP_LCD_V_RES,
        .double_buffer = false,
        .flags = {
            .buff_dma    = false,
            .buff_spiram = true,
            .sw_rotate   = false,
        },
    };

    lv_display_t *disp = bsp_display_start_with_config(&disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "[4/7] display init FAILED — дальше идти некуда");
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            ESP_LOGE(TAG, "[4/7] display dead, spinning");
        }
    }
    ESP_LOGI(TAG, "[4/7] display ok: %dx%d, heap int=%u psram=%u",
             BSP_LCD_H_RES, BSP_LCD_V_RES,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    bsp_display_backlight_on();

    /* ---- STAGE 5: экран статуса ---- */
    ESP_LOGI(TAG, "[5/7] build screen...");
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        build_status_screen();
        bsp_display_unlock();
        ESP_LOGI(TAG, "[5/7] screen built");
    } else {
        ESP_LOGE(TAG, "[5/7] display lock TIMEOUT");
    }

    /* ---- STAGE 6: тач ----
     * BSP уже создал контроллер внутри bsp_display_start_with_config()
     * и зарегистрировал его как устройство ввода LVGL. Второй раз
     * bsp_touch_new() звать нельзя — это второй I2C-девайс на тот же адрес.
     */
    ESP_LOGI(TAG, "[6/7] touch check...");
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        if (indev != NULL) {
            set_row(s_lbl_touch, "GT911 ok", COL_OK);
            ESP_LOGI(TAG, "[6/7] touch ok (indev=%p)", indev);
        } else {
            set_row(s_lbl_touch, "no input dev", COL_WARN);
            ESP_LOGW(TAG, "[6/7] no input device");
        }
        bsp_display_unlock();
    }

    /* ---- STAGE 7: финализация ---- */
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%dx%d JD9165", BSP_LCD_H_RES, BSP_LCD_V_RES);
        set_row(s_lbl_display, buf, COL_OK);
        lv_timer_create(tick_timer_cb, 1000, NULL);
        bsp_display_unlock();
    }

    ESP_LOGI(TAG, "[7/7] ### Fiona-HUD %s READY ###", HUD_VERSION);

    /* Дальше живём: этап 2 добавит сюда сеть и поток шлюза. */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "alive: uptime %lus, heap int=%u psram=%u",
                 (unsigned long)(esp_timer_get_time() / 1000000ULL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
}
