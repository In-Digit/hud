/*
 * Fiona-HUD — этап 2: Wi-Fi стек.
 *
 * Этап 1 доказал, что фундамент живой: дисплей JD9165, подсветка,
 * тач GT911, PSRAM на 200 МГц.
 *
 * Задача этапа 2 — проверить транспорт до сопроцессора:
 *   - esp_hosted поднимает линк P4 <-> C6 по SDIO;
 *   - esp_wifi_remote даёт обычный esp_wifi API поверх этого линка;
 *   - подключение к сети, получение IP, уровень сигнала;
 *   - живой ли стек целиком: DNS-резолв и TCP-соединение наружу.
 *
 * Дома шлюза Fiona-net нет, поэтому поток 0xAA пока не проверяется.
 * Но транспортный слой отлаживается здесь полностью, и в машине
 * останется только включить приём.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_private/startup_internal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "lvgl.h"
#include "esp_lcd_touch.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "bsp_board_extra.h"

#include "wifi_manager.h"
#include "hud_proto.h"
#include "data_source.h"
#include "hud_view.h"
#include "esp_lvgl_port_disp.h"

/* Учётные данные Wi-Fi: secrets.h в .gitignore, образец — secrets.h.example */
#include "secrets.h"

static const char *TAG = "HUD";

/* ------------------------------------------------------------------------- */
/*  Диагностика памяти ДО esp_hosted                                         */
/* ------------------------------------------------------------------------- */
/*
 * Порядок инициализации IDF:
 *   STAGE_CORE (по возрастанию приоритета):
 *       100 — init_heap        (куча готова)
 *       103 — add_psram_to_heap
 *       --> 110 — МЫ ЗДЕСЬ <--
 *   затем do_global_ctors() — конструкторы, где esp_hosted и стартует.
 *
 * esp_hosted инициализируется конструктором, то есть ПОСЛЕ нас.
 * Обычный __attribute__((constructor(101))) тут не годится: он выполняется
 * раньше, чем существует куча, и вешает загрузку.
 */
static void hud_preflight_heap(void)
{
    size_t int_free     = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t int_largest  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t dma_free     = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    size_t dma_largest  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    size_t dma8_free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    size_t dma8_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);

    ESP_EARLY_LOGI("HUD", "=== PREFLIGHT HEAP (до esp_hosted) ===");
    ESP_EARLY_LOGI("HUD", "  INTERNAL       free=%6u  largest=%6u",
                   (unsigned)int_free, (unsigned)int_largest);
    ESP_EARLY_LOGI("HUD", "  INT|DMA        free=%6u  largest=%6u",
                   (unsigned)dma_free, (unsigned)dma_largest);
    ESP_EARLY_LOGI("HUD", "  INT|DMA|8BIT   free=%6u  largest=%6u  (hosted просит 47616)",
                   (unsigned)dma8_free, (unsigned)dma8_largest);
    ESP_EARLY_LOGI("HUD", "=====================================");
}

ESP_SYSTEM_INIT_FN(hud_preflight, CORE, BIT(0), 110)
{
    hud_preflight_heap();
    return ESP_OK;
}

#define HUD_VERSION "0.5.0-stage5-mirror"

/* ---- Зеркало для отражения в лобовом стекле (ПРОВЕРЕНО НА УСТРОЙСТВЕ) ----
 *
 * Ось подобрана экспериментально. Терминология коварная:
 *   mirror_x — отражение по ГОРИЗОНТАЛЬНОЙ оси: меняет верх <-> низ;
 *   mirror_y — отражение по ВЕРТИКАЛЬНОЙ оси:  меняет лево <-> право.
 *
 * Рабочий вариант — mirror_y (лево<->право). Проверено: отражение
 * читается в стекле, FPS достаточный (PPA справляется).
 *
 * FPS не просел заметно: PPA гонит кадр 1024x600 RGB565 через SRM
 * на аппаратуре, CPU почти не участвует.
 */
#define HUD_MIRROR_X   false
#define HUD_MIRROR_Y   true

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
static lv_obj_t *s_lbl_wifi    = NULL;
static lv_obj_t *s_lbl_ip      = NULL;
static lv_obj_t *s_lbl_rssi    = NULL;
static lv_obj_t *s_lbl_source  = NULL;
static lv_obj_t *s_lbl_speed   = NULL;
static lv_obj_t *s_lbl_rpm     = NULL;
static lv_obj_t *s_lbl_coolant = NULL;
static lv_obj_t *s_lbl_voltage = NULL;
static lv_obj_t *s_lbl_fuel    = NULL;
static lv_obj_t *s_lbl_fuel_lvl= NULL;
static lv_obj_t *s_lbl_range   = NULL;
static lv_obj_t *s_lbl_odo     = NULL;
static lv_obj_t *s_lbl_mode    = NULL;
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
    lv_label_set_text(s_lbl_sub, "stage 4 — dashboard");
    lv_obj_set_style_text_color(s_lbl_sub, lv_color_hex(COL_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_lbl_sub, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_lbl_sub, 18, LV_PART_MAIN);

    s_lbl_display = make_row(col, "display");
    s_lbl_touch   = make_row(col, "touch");
    s_lbl_wifi    = make_row(col, "wifi");
    s_lbl_ip      = make_row(col, "ip");
    s_lbl_rssi    = make_row(col, "rssi");
    s_lbl_source  = make_row(col, "source");
    s_lbl_speed   = make_row(col, "speed");
    s_lbl_rpm     = make_row(col, "rpm");
    s_lbl_coolant = make_row(col, "coolant");
    s_lbl_voltage = make_row(col, "voltage");
    s_lbl_fuel    = make_row(col, "fuel rate");
    s_lbl_fuel_lvl= make_row(col, "fuel level");
    s_lbl_range   = make_row(col, "range");
    s_lbl_odo     = make_row(col, "odometer");
    s_lbl_mode    = make_row(col, "drive mode");
    s_lbl_mem     = make_row(col, "memory");
    s_lbl_uptime  = make_row(col, "uptime");
}

/* ------------------------------------------------------------------------- */
/*  Проверка сетевого стека (DNS + TCP)                                      */
/* ------------------------------------------------------------------------- */
/* ------------------------------------------------------------------------- */
/*  Таймер приборки                                                          */
/* ------------------------------------------------------------------------- */

static void view_timer_cb(lv_timer_t *t)
{
    (void)t;

    hud_telemetry_t tel;
    if (!data_source_get(&tel)) {
        hud_view_set_status("нет данных", 0xFFAA00);
        return;
    }

    /* Данные устарели — честно говорим об этом на экране. */
    uint32_t age = data_source_get_age_ms();
    if (age > 2000) {
        hud_view_set_status("связь потеряна", 0xFF3344);
    } else {
        hud_view_set_status("Fiona-net", 0x00FF66);
    }

    hud_view_update(&tel);
}

/* ------------------------------------------------------------------------- */
/*  Периодическое обновление (старый экран статуса, оставлен как запасной)   */
/* ------------------------------------------------------------------------- */

static void tick_timer_cb(lv_timer_t *t)
{
    (void)t;

    char buf[96];

    /* ---- Wi-Fi ---- */
    wifi_state_t ws = wifi_manager_get_state();
    uint32_t col = (ws == WIFI_STATE_CONNECTED) ? COL_OK
                 : (ws == WIFI_STATE_FAILED)    ? COL_ERR
                 : (ws == WIFI_STATE_OFF)       ? COL_TEXT
                 : COL_WARN;
    snprintf(buf, sizeof(buf), "%s (dc %lu)",
             wifi_manager_state_name(),
             (unsigned long)wifi_manager_get_disconnect_count());
    set_row(s_lbl_wifi, buf, col);

    /* ---- IP ---- */
    char ip[16];
    wifi_manager_get_ip(ip, sizeof(ip));
    set_row(s_lbl_ip, ip, (ws == WIFI_STATE_CONNECTED) ? COL_OK : COL_TEXT);

    /* ---- RSSI ---- */
    int8_t rssi = wifi_manager_get_rssi();
    if (ws == WIFI_STATE_CONNECTED) {
        snprintf(buf, sizeof(buf), "%d dBm", rssi);
        set_row(s_lbl_rssi, buf, (rssi > -67) ? COL_OK : (rssi > -80) ? COL_WARN : COL_ERR);
    } else {
        set_row(s_lbl_rssi, "—", COL_TEXT);
    }

    /* ---- Источник данных ---- */
    hud_telemetry_t tel;
    if (data_source_get(&tel)) {
        uint32_t pkts = data_source_get_packet_count();
        uint32_t errs = data_source_get_parse_errors();
        uint32_t age  = data_source_get_age_ms();

        const char *src = (data_source_get_mode() == DATA_SOURCE_UDP) ? "udp" : "synth";
        snprintf(buf, sizeof(buf), "%s #%lu e%lu %lums",
                 src, (unsigned long)pkts, (unsigned long)errs, (unsigned long)age);
        set_row(s_lbl_source, buf, (age < 1000) ? COL_OK : COL_WARN);

        if (tel.valid_speed) {
            snprintf(buf, sizeof(buf), "%u km/h", (unsigned)tel.speed_kmh);
            set_row(s_lbl_speed, buf, COL_TITLE);
        } else {
            set_row(s_lbl_speed, "—", COL_TEXT);
        }

        if (tel.valid_rpm) {
            snprintf(buf, sizeof(buf), "%u", (unsigned)tel.rpm);
            set_row(s_lbl_rpm, buf, COL_TITLE);
        } else {
            set_row(s_lbl_rpm, "—", COL_TEXT);
        }

        if (tel.valid_coolant) {
            snprintf(buf, sizeof(buf), "%d °C", (int)tel.coolant_c);
            set_row(s_lbl_coolant, buf,
                    (tel.coolant_c > 105) ? COL_ERR : COL_OK);
        } else {
            set_row(s_lbl_coolant, "—", COL_TEXT);
        }

        if (tel.valid_voltage) {
            snprintf(buf, sizeof(buf), "%.1f V", tel.voltage_v);
            set_row(s_lbl_voltage, buf,
                    (tel.voltage_v < 11.0f) ? COL_ERR : COL_OK);
        } else {
            set_row(s_lbl_voltage, "—", COL_TEXT);
        }

        if (tel.valid_fuel_rate) {
            snprintf(buf, sizeof(buf), "%.1f l/h", tel.fuel_rate_lph);
            set_row(s_lbl_fuel, buf, COL_TEXT);
        } else {
            set_row(s_lbl_fuel, "—", COL_TEXT);
        }

        /* --- поля потока мозга --- */
        if (tel.valid_fuel_level) {
            uint32_t c = (tel.fuel_liters < 7.0f) ? COL_ERR
                       : (tel.fuel_liters < 15.0f) ? COL_WARN : COL_OK;
            snprintf(buf, sizeof(buf), "%.0f l", tel.fuel_liters);
            set_row(s_lbl_fuel_lvl, buf, c);
        } else {
            set_row(s_lbl_fuel_lvl, "—", COL_TEXT);
        }

        if (tel.valid_range_km) {
            snprintf(buf, sizeof(buf), "%u km", (unsigned)tel.range_km);
            set_row(s_lbl_range, buf, COL_TEXT);
        } else {
            set_row(s_lbl_range, "—", COL_TEXT);
        }

        if (tel.valid_odo_km) {
            snprintf(buf, sizeof(buf), "%lu km", (unsigned long)tel.odo_km);
            set_row(s_lbl_odo, buf, COL_TEXT);
        } else {
            set_row(s_lbl_odo, "—", COL_TEXT);
        }

        if (tel.valid_drive_mode) {
            snprintf(buf, sizeof(buf), "%u style %u",
                     (unsigned)tel.drive_mode, (unsigned)tel.driving_style);
            set_row(s_lbl_mode, buf, COL_TEXT);
        } else {
            set_row(s_lbl_mode, "—", COL_TEXT);
        }
    } else {
        set_row(s_lbl_source, "нет данных", COL_WARN);
    }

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
    ESP_LOGI(TAG, "[0/8] heap: int=%u psram=%u total_psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));

    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        ESP_LOGE(TAG, "[0/8] PSRAM НЕ ИНИЦИАЛИЗИРОВАН — это и есть причина");
    }

    /* ---- STAGE 1: NVS ---- */
    ESP_LOGI(TAG, "[1/8] NVS init...");
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "[1/8] NVS needs erase");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "[1/8] NVS ok");

    /* ---- STAGE 2: подсветка ДО дисплея ----
     * Намеренно рано: если после этого экран засветится белым/серым,
     * значит подсветка жива, а проблема в инициализации панели.
     * Если останется тёмным — проблема в подсветке или раньше.
     *
     * ВАЖНО: bsp_display_backlight_on() сама по себе не работает до
     * bsp_display_new() — LEDC-таймер настраивается внутри него.
     * Поэтому сначала bsp_display_brightness_init() явно.
     */
    ESP_LOGI(TAG, "[2/8] backlight early-on (диагностика)...");
    esp_err_t bl_init = bsp_display_brightness_init();
    ESP_LOGI(TAG, "[2/8] brightness_init: %s", esp_err_to_name(bl_init));
    esp_err_t bl = bsp_display_brightness_set(100);
    ESP_LOGI(TAG, "[2/8] brightness_set(100): %s", esp_err_to_name(bl));
    if (bl != ESP_OK) {
        ESP_LOGE(TAG, "[2/8] ПОДСВЕТКА НЕ ВКЛЮЧИЛАСЬ");
    }

    /* ---- STAGE 3: аудиокодек (не критичен) ---- */
    ESP_LOGI(TAG, "[3/8] audio codec init...");
    esp_err_t codec_ret = bsp_extra_codec_init();
    if (codec_ret != ESP_OK) {
        ESP_LOGW(TAG, "[3/8] codec failed: %s (не критично)", esp_err_to_name(codec_ret));
    } else {
        ESP_LOGI(TAG, "[3/8] codec ok");
    }

    /* ---- STAGE 4: дисплей + LVGL ---- */
    ESP_LOGI(TAG, "[4/8] display start...");

    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    lvgl_cfg.task_stack = 10240;

    bsp_display_cfg_t disp_cfg = {
        .lvgl_port_cfg = lvgl_cfg,
        .buffer_size   = BSP_LCD_H_RES * BSP_LCD_V_RES,
        .double_buffer = false,
        .flags = {
            .buff_dma    = false,
            .buff_spiram = true,
            /* sw_rotate=true нужен, чтобы создался PPA-контекст.
             * Сам поворот остаётся 0 — мы используем только зеркало. */
            .sw_rotate   = true,
        },
    };

    lv_display_t *disp = bsp_display_start_with_config(&disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "[4/8] display init FAILED — дальше идти некуда");
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            ESP_LOGE(TAG, "[4/8] display dead, spinning");
        }
    }
    ESP_LOGI(TAG, "[4/8] display ok: %dx%d, heap int=%u psram=%u",
             BSP_LCD_H_RES, BSP_LCD_V_RES,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    bsp_display_backlight_on();

    /* ---- Зеркало (HUD-режим) ---- */
    ESP_LOGI(TAG, "зеркало: x=%d y=%d", (int)HUD_MIRROR_X, (int)HUD_MIRROR_Y);
    lvgl_port_disp_set_mirror(disp, HUD_MIRROR_X, HUD_MIRROR_Y);

    /* ---- STAGE 5: приборка ---- */
    ESP_LOGI(TAG, "[5/8] приборка...");
    if (bsp_display_lock(pdMS_TO_TICKS(5000))) {
        hud_view_init();
        hud_view_set_status("запуск...", 0x00C8FF);
        bsp_display_unlock();
        ESP_LOGI(TAG, "[5/8] приборка создана");
    } else {
        ESP_LOGE(TAG, "[5/8] display lock TIMEOUT");
    }

    /* ---- STAGE 6: тач ----
     * BSP уже создал контроллер внутри bsp_display_start_with_config()
     * и зарегистрировал его как устройство ввода LVGL. Второй раз
     * bsp_touch_new() звать нельзя — это второй I2C-девайс на тот же адрес.
     */
    ESP_LOGI(TAG, "[6/8] touch check...");
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        if (indev != NULL) {
            set_row(s_lbl_touch, "GT911 ok", COL_OK);
            ESP_LOGI(TAG, "[6/8] touch ok (indev=%p)", indev);
        } else {
            set_row(s_lbl_touch, "no input dev", COL_WARN);
            ESP_LOGW(TAG, "[6/8] no input device");
        }
        bsp_display_unlock();
    }

    /* ---- STAGE 7: Wi-Fi через C6 ---- */
    ESP_LOGI(TAG, "[7/8] wifi init (esp_hosted через SDIO)...");
    ESP_LOGI(TAG, "[7/8] heap ДО wifi: int=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        set_row(s_lbl_wifi, "starting", COL_WARN);
        bsp_display_unlock();
    }

    esp_err_t werr = wifi_manager_init();
    if (werr != ESP_OK) {
        ESP_LOGE(TAG, "[7/8] wifi_manager_init FAILED: %s", esp_err_to_name(werr));
        if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
            set_row(s_lbl_wifi, "init failed", COL_ERR);
            bsp_display_unlock();
        }
    } else {
        ESP_LOGI(TAG, "[7/8] heap ПОСЛЕ wifi: int=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

        ESP_LOGI(TAG, "[7/8] connecting to \"%s\"...", HUD_WIFI_SSID);
        esp_err_t cerr = wifi_manager_connect(HUD_WIFI_SSID, HUD_WIFI_PASS, 30000);
        if (cerr == ESP_OK) {
            char ip[16];
            wifi_manager_get_ip(ip, sizeof(ip));
            ESP_LOGI(TAG, "[7/8] wifi CONNECTED, ip=%s, rssi=%d dBm",
                     ip, wifi_manager_get_rssi());
        } else {
            ESP_LOGE(TAG, "[7/8] wifi connect failed: %s", esp_err_to_name(cerr));
        }

        /* ---- Источник телеметрии ----
         * Пока шлюза в сети нет — внутренний генератор.
         * Он формирует НАСТОЯЩИЕ 52-байт пакеты и гонит их через тот же
         * парсер, что и UDP. Переключение режима ничего не меняет
         * в потребителях данных.
         */
        ESP_LOGI(TAG, "[7/8] data_source: SYNTH (эмулятор пакетов шлюза)");
        esp_err_t derr = data_source_start(DATA_SOURCE_SYNTH);
        if (derr != ESP_OK) {
            ESP_LOGE(TAG, "[7/8] data_source_start failed: %s", esp_err_to_name(derr));
        }
    }

    /* ---- STAGE 8: финализация ---- */
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%dx%d JD9165", BSP_LCD_H_RES, BSP_LCD_V_RES);
        set_row(s_lbl_display, buf, COL_OK);
        /* Таймер приборки: обновление 4 Гц из снимка данных. */
        lv_timer_create(view_timer_cb, 250, NULL);
        bsp_display_unlock();
    }

    ESP_LOGI(TAG, "[8/8] ### Fiona-HUD %s READY ###", HUD_VERSION);

    /* Дальше живём: этап 3 добавит приём потока шлюза. */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));

        hud_telemetry_t tel;
        if (data_source_get(&tel)) {
            ESP_LOGI(TAG, "gw: spd=%u rpm=%u cool=%d batt=%.1f lph=%.1f | %s #%lu age=%lums err=%lu",
                     tel.valid_speed ? (unsigned)tel.speed_kmh : 0,
                     tel.valid_rpm ? tel.rpm : 0,
                     tel.valid_coolant ? (int)tel.coolant_c : 0,
                     tel.valid_voltage ? tel.voltage_v : 0.0f,
                     tel.valid_fuel_rate ? tel.fuel_rate_lph : 0.0f,
                     (data_source_get_mode() == DATA_SOURCE_UDP) ? "udp" : "synth",
                     (unsigned long)data_source_get_packet_count(),
                     (unsigned long)data_source_get_age_ms(),
                     (unsigned long)data_source_get_parse_errors());
            ESP_LOGI(TAG, "br: fuel=%.0fL range=%u odo=%lu mode=%u style=%u vol=%u light=%u",
                     tel.valid_fuel_level ? tel.fuel_liters : -1.0f,
                     tel.valid_range_km ? (unsigned)tel.range_km : 0,
                     tel.valid_odo_km ? (unsigned long)tel.odo_km : 0,
                     tel.valid_drive_mode ? (unsigned)tel.drive_mode : 0,
                     tel.valid_driving_style ? (unsigned)tel.driving_style : 0,
                     tel.valid_volume ? (unsigned)tel.volume : 0,
                     tel.valid_ambient_light ? (unsigned)tel.ambient_light_pct : 0);
        } else {
            ESP_LOGW(TAG, "data: ещё нет пакетов, wifi=%s", wifi_manager_state_name());
        }
    }
}
