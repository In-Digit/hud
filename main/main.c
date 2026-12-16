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
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_private/startup_internal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "nvs_flash.h"

#include "lvgl.h"
#include "esp_lcd_touch.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "bsp_board_extra.h"

#include "wifi_manager.h"
#include "esp_http_client.h"
#include "cJSON.h"
#include "hud_proto.h"
#include "data_source.h"
#include "hud_view.h"
#include "sound.h"
#include "drive_state.h"
#include "sound_events.h"
#include "rtc_driver.h"
#include "ntp_sync.h"
#include "logger.h"
#include "hud_state.h"
#include "ui_config.h"
#include "refuel_panel.h"
#include "refuel_flow.h"
#include "stations.h"
#include "tires.h"
#include "trip.h"
#include "ota_update.h"
#include "refuel_log.h"
#include "refuel_panel.h"
#include "splash.h"
#include "nav.h"
#include "extra_screens.h"
#include "ftp_server.h"
#include "udp_cmd.h"
#include "gui_assets.h"
#include "esp_lvgl_port_disp.h"
#include "backlight.h"
#include "light_screen.h"
#include "fatigue.h"
#include "location.h"
#include "weather.h"
#include "triplog.h"
#include "ui_mainScreen.h"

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

#define HUD_VERSION "0.7.0-stage7-clock"

/* ============================================================================
 * РЕЖИМЫ ОТОБРАЖЕНИЯ
 * ============================================================================
 *
 * Зеркало (HUD под лобовое) переключается ОДИНОЧНЫМ кликом по зоне
 * в центре экрана (там, где коты/стрелки). Не дефайном.
 *
 * Терминология коварная:
 *   mirror_x — по ГОРИЗОНТАЛЬНОЙ оси: верх <-> низ;
 *   mirror_y — по ВЕРТИКАЛЬНОЙ оси:   лево <-> право.
 * Для лобового стекла проверен mirror_y.
 *
 * Стоимость: PPA гонит кадр через SRM на аппаратуре, просадки FPS нет.
 */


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

/* Достоверность системного времени (RTC или NTP). */
static bool g_time_valid = false;

/* Ручной интернет-режим: ставится ТОЛЬКО кликом по иконке Wi-Fi.
 * Эмулятор данных возможен только при этом флаге И на домашней/рабочей
 * сети. Если C6 сам вернулся к домашней сети (по своей памяти) — флага
 * нет, эмулятор молчит: без клика он не включается вообще. */
static bool g_manual_internet = false;

/* Дисплей и режимы отображения.
 *   зеркало  — HUD под лобовое (переключается одиночным кликом по центру);
 *   облегчённый макет — переключается двойным тапом (пока задел).
 */
static lv_display_t *g_disp      = NULL;
static bool          g_light_ui  = false;

/* Зеркало экрана — три состояния по кругу (клик по центру):
 *   0 NORMAL — как есть;
 *   1 MIRROR_Y — отражение по вертикали (текущий режим HUD);
 *   2 MIRROR_X — отражение по горизонтали;
 *   дальше снова 0. */
typedef enum {
    MIRROR_NORMAL = 0,
    MIRROR_Y,
    MIRROR_X,
    MIRROR_STATES_COUNT
} mirror_mode_t;

static mirror_mode_t g_mirror = MIRROR_NORMAL;

/* Применить режим зеркала к дисплею и подсветке. */
static void apply_mirror(void)
{
    bool mx = (g_mirror == MIRROR_X);
    bool my = (g_mirror == MIRROR_Y);

    if (g_disp != NULL) {
        lvgl_port_disp_set_mirror(g_disp, mx, my);
    }
    /* В HUD (любое зеркало) яркость всегда 100%: отражение теряет свет. */
    backlight_set_hud(g_mirror != MIRROR_NORMAL);

    static const char *names[] = { "НОРМА", "зеркало Y", "зеркало X" };
    ESP_LOGI(TAG, "зеркало: %s (x=%d y=%d)", names[g_mirror], (int)mx, (int)my);
}

/* Обработчики зоны в центре. */
static void on_zone_single(void)
{
    /* По кругу: норма -> зеркало Y -> зеркало X -> норма. */
    g_mirror = (mirror_mode_t)((g_mirror + 1) % MIRROR_STATES_COUNT);
    apply_mirror();
}

/*
 * РУЧНОЕ переключение сети по клику на иконку Wi-Fi.
 *
 * Единственный способ включить ЭМУЛЯТОР: либо мы в машине — тогда
 * переключаемся на домашнюю/рабочую сеть (эмулятор поднимет сторож
 * по сети), либо мы дома в пустой сети — и клик возвращает нас
 * в машину. Никакого авто-эмулятора при загрузке.
 */
static bool ap_list_has(const wifi_ap_record_t *recs, uint16_t n, const char *ssid);

/* Готова ли сеть для UDP-команд: есть рабочий IP (не 0.0.0.0). */
static bool udp_net_ready(void)
{
    char ip[16] = "";
    wifi_manager_get_ip(ip, sizeof(ip));
    return (ip[0] != 0 && strcmp(ip, "0.0.0.0") != 0 &&
            wifi_manager_get_state() == WIFI_STATE_CONNECTED);
}

/* Forward: объявлены ниже в файле. */
static void maybe_fetch_weather(void);
static bool clock_sync_from_internet(void);

/* После подключения к интернету по клику: сверяем часы и тянем погоду. */
static void inet_post_connect(void)
{
    if (!g_time_valid) {
        ESP_LOGI(TAG, "[wifi] синхронизирую время");
        clock_sync_from_internet();
    }
    maybe_fetch_weather();
}

static void wifi_toggle_task(void *arg)
{
    (void)arg;

    const char *cur = wifi_manager_get_connected_ssid();
    bool in_car = (cur[0] != 0 && strcmp(cur, HUD_DATA_SSID) == 0);
    bool on_inet = (cur[0] != 0 && !in_car);

    if (in_car) {
        /* Из машины — в интернет, РУЧНОЙ режим. */
        ESP_LOGI(TAG, "[wifi] из машины в интернет (ручной)");
        g_manual_internet = true;
        /* static: 32 записи (~2 КБ) нельзя держать на стеке задачи. */
        static wifi_ap_record_t recs[32];
        uint16_t n = 0;
        if (wifi_manager_scan_all(recs, 32, &n)) {
            vTaskDelay(pdMS_TO_TICKS(3000));   /* пауза после скана: C6 */
            for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
                if (ap_list_has(recs, n, HUD_INET_NETS[i][0])) {
                    ESP_LOGI(TAG, "[wifi] подключение к \"%s\"", HUD_INET_NETS[i][0]);
                    esp_err_t e = wifi_manager_connect_ex(HUD_INET_NETS[i][0], HUD_INET_NETS[i][1],
                                                          15000, false);
                    if (e == ESP_OK) {
                        inet_post_connect();
                    }
                    break;
                }
            }
        }
    } else if (on_inet) {
        /* Из интернета — обратно в машину, ручной режим снят. */
        ESP_LOGI(TAG, "[wifi] возврат в сеть машины");
        g_manual_internet = false;
        wifi_manager_disconnect();
        vTaskDelay(pdMS_TO_TICKS(3000));   /* пауза после disconnect */
        wifi_manager_connect_ex(HUD_DATA_SSID, HUD_DATA_PASS, 15000, true);
    } else {
        /* Никуда не подключены — идём в интернет (там погода/эмулятор). */
        ESP_LOGI(TAG, "[wifi] не подключены — иду в интернет");
        g_manual_internet = true;
        static wifi_ap_record_t recs2[32];
        wifi_ap_record_t *recs = recs2;
        uint16_t n = 0;
        if (wifi_manager_scan_all(recs, 32, &n)) {
            vTaskDelay(pdMS_TO_TICKS(3000));   /* пауза после скана: C6 */
            for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
                if (ap_list_has(recs, n, HUD_INET_NETS[i][0])) {
                    ESP_LOGI(TAG, "[wifi] подключение к \"%s\"", HUD_INET_NETS[i][0]);
                    esp_err_t e = wifi_manager_connect_ex(HUD_INET_NETS[i][0], HUD_INET_NETS[i][1],
                                                          15000, false);
                    if (e == ESP_OK) {
                        inet_post_connect();
                    }
                    break;
                }
            }
        }
    }

    vTaskDelete(NULL);
    return;
}

static void on_wifi_click(void)
{
    /* Не блокируем LVGL-таймер сетевыми переключениями. */
    xTaskCreate(wifi_toggle_task, "wifi_toggle", 6144, NULL, 3, NULL);
}

/* Заправка попадает в лог поездок — это ценное событие для анализа. */
static hud_state_t g_state;   /* объявлено до первого использования */

/* Кнопка «ЗАПРАВИЛСЯ»: задача (Wi-Fi нельзя в LVGL-контексте). */
static void refuel_button_task(void *arg);
static void on_refueled_click(void)
{
    xTaskCreate(refuel_button_task, "refuel_btn", 8192, NULL, 3, NULL);
}

static void on_refuel_confirm(refuel_mode_t mode, float liters,
                              float odo_miles, float price)
{
    /* Цена из ручного ввода — для расчёта стоимости поездки. */
    if (price > 0.0f) {
        trip_set_fuel_price(price);
    }

    /* Цену фиксируем в состоянии — по ней считаем стоимость поездок. */
    if (price > 0.0f) {
        g_state.fuelPrice = price;
        ESP_LOGI(TAG, "цена топлива из шторки: %.2f ₽/л", price);
    }

    char buf[112];
    if (mode == REFUEL_MODE_CALIB) {
        snprintf(buf, sizeof(buf), "калибровка полного бака: %.0f л, одометр %.0f миль",
                 liters, odo_miles);
    } else if (mode == REFUEL_MODE_INIT) {
        snprintf(buf, sizeof(buf), "инициализация: в баке %.0f л, одометр %.0f миль",
                 liters, odo_miles);
    } else {
        snprintf(buf, sizeof(buf), "заправка +%.0f л", liters);
    }
    triplog_event(buf);

    /* Журнал заправок на карте: ручной ввод тоже факт заправки. */
    {
        const char *st = refuel_panel_station();
        uint32_t odo_km = 0;
        if (g_state.validOdo) {
            odo_km = g_state.odoKm;
        }
        refuel_log_add(0, liters, price, st, true, odo_km);
    }
}

/* ------------------------------------------------------------------------- */
/*  Сервисный режим: FTP для доступа к SD-карте                              */
/* ------------------------------------------------------------------------- */
/*
 * Клик по иконке сервера (правый нижний угол):
 *   1. останавливаем ВСЮ фоновую логику (флагом, не удаляя задачи);
 *   2. экран бледнеет, живой остаётся только иконка сервера;
 *   3. перебор сетей: дом -> работа -> мобильный -> машинная;
 *   4. поднимаем FTP (порт 21);
 *   5. в статусной строке — имя сети и IP.
 * Повторный клик — всё обратно.
 *
 * Почему карта в единоличном владении: логгер, трип-лог и звук остановлены,
 * поэтому FAT никто не трогает кроме FTP. Блокировки не нужны.
 */

static volatile bool g_service_mode = false;

/* Сеть машины поднята: с этого момента играем стартовый звук и снимаем
 * заставку. Раньше звук играл сразу после READY — не дождавшись сети,
 * и на фоне заставки это выглядело нестройно. */
static volatile bool g_car_net_ready = false;

/* Заставка держится, пока не подключимся к сети машины.
 * Это единственный признак «система на месте и работает». */
static bool splash_ready(void)
{
    if (g_car_net_ready) {
        return true;
    }
    const char *cur = wifi_manager_get_connected_ssid();
    return (cur[0] != 0 && strcmp(cur, HUD_DATA_SSID) == 0);
}
static lv_obj_t *s_grey_overlay = NULL;

static void service_status(const char *text, uint32_t color)
{
    if (bsp_display_lock(pdMS_TO_TICKS(500))) {
        hud_view_set_status(text, color);
        bsp_display_unlock();
    }
}

/* Отрисовка сервисного экрана (LVGL-контекст). */
static void service_ui_enter(void)
{
    if (!bsp_display_lock(pdMS_TO_TICKS(1000))) return;

    /* Оверлей — на ВЕРХНИЙ слой: работает и в полном, и в облегчённом
     * макете (они переключаются, а верхний слой общий). */
    if (s_grey_overlay == NULL) {
        s_grey_overlay = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(s_grey_overlay);
        lv_obj_set_size(s_grey_overlay, LV_PCT(100), LV_PCT(100));
        lv_obj_set_pos(s_grey_overlay, 0, 0);
        lv_obj_set_style_bg_color(s_grey_overlay, lv_color_hex(0x202020), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_grey_overlay, LV_OPA_80, LV_PART_MAIN);
        lv_obj_remove_flag(s_grey_overlay, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_remove_flag(s_grey_overlay, LV_OBJ_FLAG_HIDDEN);

    /* Иконку сервера переносим на верхний слой — иначе оверлей её накроет
     * и клик для выхода не дойдёт. */
    if (ui_ImageServerOn != NULL) {
        lv_obj_set_parent(ui_ImageServerOn, lv_layer_top());
        lv_obj_move_foreground(ui_ImageServerOn);
    }

    /* Строка статуса (SSID + IP) тоже поверх оверлея — иначе не читается.
     * Переносим на верхний слой и двигаем вперёд. */
    if (ui_LabelDashStatusDown != NULL) {
        lv_obj_set_parent(ui_LabelDashStatusDown, lv_layer_top());
        lv_obj_move_foreground(ui_LabelDashStatusDown);
    }
    bsp_display_unlock();
}

static void service_ui_exit(void)
{
    if (!bsp_display_lock(pdMS_TO_TICKS(1000))) return;
    if (s_grey_overlay != NULL) {
        lv_obj_add_flag(s_grey_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    /* Иконку возвращаем на приборку. */
    if (ui_ImageServerOn != NULL && ui_mainScreen != NULL) {
        lv_obj_set_parent(ui_ImageServerOn, ui_mainScreen);
        lv_obj_set_pos(ui_ImageServerOn, 930, 500);
    }

    /* Строку статуса возвращаем. */
    if (ui_LabelDashStatusDown != NULL && ui_mainScreen != NULL) {
        lv_obj_set_parent(ui_LabelDashStatusDown, ui_mainScreen);
        lv_obj_set_align(ui_LabelDashStatusDown, LV_ALIGN_BOTTOM_MID);
    }
    bsp_display_unlock();
}

/* Остановить/возобновить всю фоновую логику. */
/* Остановить/возобновить фоновую логику.
 *
 * ВАЖНО про логгер: пауза ставится НЕ здесь, а позже — прямо перед
 * подъёмом FTP (см. service_task). До этого карту никто не трогает,
 * и лог нужен: без него падение в поиске сети оставляло пустой файл
 * (именно так мы потеряли диагностику 2026-12-12). */
static void service_pause_background(bool pause)
{
    if (pause) {
        data_source_stop();
        triplog_set_paused(true);
        sound_stop();
        ESP_LOGI(TAG, "[service] фон остановлен (логгер пока пишет)");
    } else {
        triplog_set_paused(false);
        data_source_start(DATA_SOURCE_UDP);
        ESP_LOGI(TAG, "[service] фон возобновлён");
    }
}

/* Подключиться к любой доступной сети: дом -> работа -> мобильный -> машина.
 * Возвращает SSID в out_ssid ("" если никуда).
 *
 * ВАЖНО: перед сканом ОТКЛЮЧАЕМСЯ от текущей сети. HUD в этот момент уже
 * сидит в Fiona-net, а скан на esp_hosted при активном соединении отбивается
 * (ESP_ERR_WIFI_STATE) — тогда список сетей пуст и мы «не находим» то,
 * что реально в эфире.
 */
static void service_connect_any(char *out_ssid, size_t out_len)
{
    out_ssid[0] = 0;

    static wifi_ap_record_t recs[32];
    uint16_t n = 0;
    bool scanned = false;

    /* 1. Отключиться от текущей сети, дать стеку успокоиться. */
    ESP_LOGI(TAG, "[service] отключаюсь (state=%s)",
             wifi_manager_state_name());
    wifi_manager_disconnect();
    vTaskDelay(pdMS_TO_TICKS(3000));
    ESP_LOGI(TAG, "[service] после отключения (state=%s)",
             wifi_manager_state_name());

    /* 2. Скан (до 3 попыток). */
    for (int attempt = 1; attempt <= 3; attempt++) {
        ESP_LOGI(TAG, "[service] скан, попытка %d/3", attempt);
        scanned = wifi_manager_scan_all(recs, 32, &n);
        vTaskDelay(pdMS_TO_TICKS(3000));
        if (scanned && n > 0) {
            break;
        }
        scanned = false;
    }

    if (scanned && n > 0) {
        ESP_LOGI(TAG, "[service] скан нашёл %u сетей (state=%s)",
                 (unsigned)n, wifi_manager_state_name());
    } else {
        /* Скан не удался — попробуем слепо по списку: connect_ex сам
         * попытается найти сеть. Лучше попытка, чем «нет сети». */
        ESP_LOGW(TAG, "[service] скан не дал результата — пробую слепо");
        n = 0;
    }

    /* 3. Интернет-сети по приоритету.
     * C6 на слабом сигнале часто отбивает первую попытку (reason=205
     * CONNECTION_FAIL) и подключается со второй-третьей. Даём по 3 попытки
     * на сеть и проверяем ФАКТ после каждой. */
    for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
        const char *ssid = HUD_INET_NETS[i][0];
        const char *pass = HUD_INET_NETS[i][1];

        if (n > 0 && !ap_list_has(recs, n, ssid)) {
            ESP_LOGI(TAG, "[service] \"%s\" не в эфире — пропуск", ssid);
            continue;
        }

        for (int attempt = 1; attempt <= 3; attempt++) {
            ESP_LOGI(TAG, "[service] \"%s\" попытка %d/3", ssid, attempt);
            esp_err_t e = wifi_manager_connect_ex(ssid, pass, 20000, false);

            /* Проверяем ФАКТ, а не только код возврата: connect_ex мог
             * выйти по таймауту за миллисекунды до события CONNECTED. */
            const char *actual = wifi_manager_get_connected_ssid();
            if (actual[0] != 0 && strcmp(actual, ssid) == 0) {
                char ip[16] = "";
                wifi_manager_get_ip(ip, sizeof(ip));
                if (ip[0] != 0 && strcmp(ip, "0.0.0.0") != 0) {
                    ESP_LOGI(TAG, "[service] подключился к \"%s\" (%s)", ssid, ip);
                    snprintf(out_ssid, out_len, "%s", ssid);
                    return;
                }
            }

            ESP_LOGW(TAG, "[service] \"%s\" попытка %d не вышла: %s (state=%s)",
                     ssid, attempt, esp_err_to_name(e), wifi_manager_state_name());

            /* Даём стеку шанс: он мог ещё подключаться. */
            vTaskDelay(pdMS_TO_TICKS(3000));

            actual = wifi_manager_get_connected_ssid();
            if (actual[0] != 0 && strcmp(actual, ssid) == 0) {
                char ip[16] = "";
                wifi_manager_get_ip(ip, sizeof(ip));
                ESP_LOGI(TAG, "[service] \"%s\" подключился с задержкой (%s)",
                         ssid, ip[0] ? ip : "нет IP");
                snprintf(out_ssid, out_len, "%s", ssid);
                return;
            }

            wifi_manager_disconnect();
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    /* 4. Машинная сеть — последней (FTP работает и без интернета). */
    if (n == 0 || ap_list_has(recs, n, HUD_DATA_SSID)) {
        for (int attempt = 1; attempt <= 3; attempt++) {
            ESP_LOGI(TAG, "[service] \"%s\" попытка %d/3", HUD_DATA_SSID, attempt);
            esp_err_t e = wifi_manager_connect_ex(HUD_DATA_SSID, HUD_DATA_PASS,
                                                  20000, true);
            const char *actual = wifi_manager_get_connected_ssid();
            if (actual[0] != 0 && strcmp(actual, HUD_DATA_SSID) == 0) {
                char ip[16] = "";
                wifi_manager_get_ip(ip, sizeof(ip));
                if (ip[0] != 0 && strcmp(ip, "0.0.0.0") != 0) {
                    ESP_LOGI(TAG, "[service] подключился к \"%s\" (%s)",
                             HUD_DATA_SSID, ip);
                    snprintf(out_ssid, out_len, "%s", HUD_DATA_SSID);
                    return;
                }
            }
            ESP_LOGW(TAG, "[service] \"%s\" попытка %d не вышла: %s",
                     HUD_DATA_SSID, attempt, esp_err_to_name(e));
            vTaskDelay(pdMS_TO_TICKS(3000));
            actual = wifi_manager_get_connected_ssid();
            if (actual[0] != 0 && strcmp(actual, HUD_DATA_SSID) == 0) {
                char ip[16] = "";
                wifi_manager_get_ip(ip, sizeof(ip));
                snprintf(out_ssid, out_len, "%s", HUD_DATA_SSID);
                ESP_LOGI(TAG, "[service] \"%s\" подключился с задержкой (%s)",
                         HUD_DATA_SSID, ip[0] ? ip : "нет IP");
                return;
            }
            wifi_manager_disconnect();
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    ESP_LOGW(TAG, "[service] ни к одной сети не подключился");
}

/* Задача сервисного режима (Wi-Fi нельзя трогать из LVGL). */
static void service_task(void *arg)
{
    bool enter = (bool)(intptr_t)arg;

    if (enter) {
        /* Флаг ставим ПЕРВЫМ: net_boot_task и wifi_toggle увидят его и
         * выйдут, не мешая нам переключать сети. */
        g_service_mode = true;
        ESP_LOGI(TAG, "[service] === ВХОД В СЕРВИСНЫЙ РЕЖИМ ===");

        /* net_boot_task мог быть внутри connect_ex (таймаут 15 с) — ждём,
         * пока он закончит и отпустит станцию. Активно отключаемся, чтобы
         * его попытка не «выиграла» гонку. */
        for (int i = 0; i < 20; i++) {
            wifi_state_t ws = wifi_manager_get_state();
            if (ws != WIFI_STATE_CONNECTING && ws != WIFI_STATE_CONNECTED) {
                break;
            }
            if (i == 0) {
                ESP_LOGI(TAG, "[service] жду освобождения станции (state=%s)",
                         wifi_manager_state_name_of(ws));
            }
            wifi_manager_disconnect();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        ESP_LOGI(TAG, "[service] станция свободна (state=%s)",
                 wifi_manager_state_name());

        service_pause_background(true);

        ESP_LOGI(TAG, "[service] шаг: ui_enter");
        service_ui_enter();

        ESP_LOGI(TAG, "[service] шаг: status");
        service_status("поиск сети...", 0xFFFF00);

        /* Пока идёт поиск сети и подъём FTP — показываем заставку.
         * Это долгая операция (до 20 с), и лучше видеть, что идёт работа. */
        ESP_LOGI(TAG, "[service] шаг: заставка");
        if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
            splash_show_busy();
            bsp_display_unlock();
        } else {
            ESP_LOGW(TAG, "[service] display_lock не получен");
        }
        ESP_LOGI(TAG, "[service] шаг: поиск сети");

        char ssid[33] = "";
        service_connect_any(ssid, sizeof(ssid));

        if (ssid[0] == 0) {
            service_status("нет сети - FTP не поднят", 0xFF5555);
            splash_hide_async();
            vTaskDelete(NULL);
            return;
        }

        char ip[16] = "";
        wifi_manager_get_ip(ip, sizeof(ip));

        /* Карту сейчас начнёт трогать FTP — с этого момента логгер
         * на карту не пишет. Ставим паузу максимально поздно. */
        ESP_LOGI(TAG, "[service] пауза логгера перед FTP");
        logger_set_paused(true);

        ftp_server_start();
        vTaskDelay(pdMS_TO_TICKS(500));

        char st[64];
        snprintf(st, sizeof(st), "%s  %s", ssid, ip[0] ? ip : "нет IP");
        service_status(st, 0x00FF66);
        ESP_LOGI(TAG, "[service] FTP готов: %s", st);

        /* Работа готова — заставка больше не нужна. */
        splash_hide_async();

    } else {
        ftp_server_stop();
        logger_set_paused(false);   /* FTP остановлен — карта свободна */
        service_status("возврат в работу...", 0xFFFF00);

        /* Выход тоже небыстрый: отключиться, найти сеть машины, подключиться.
         * Показываем заставку, чтобы не смотреть на замерший экран. */
        if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
            splash_show_busy();
            bsp_display_unlock();
        }

        /* Назад в сеть машины. */
        wifi_manager_disconnect();
        vTaskDelay(pdMS_TO_TICKS(2000));
        wifi_manager_connect_ex(HUD_DATA_SSID, HUD_DATA_PASS, 15000, true);
        vTaskDelay(pdMS_TO_TICKS(1500));

        service_pause_background(false);
        service_ui_exit();
        g_service_mode = false;

        /* Сеть машины поднята — работаем дальше. */
        splash_hide_async();
        ESP_LOGI(TAG, "[service] режим выключен");
    }

    vTaskDelete(NULL);
}

static void on_server_click(void)
{
    if (g_service_mode) {
        /* Повторный клик — выходим. */
        xTaskCreate(service_task, "service_off", 8192, (void *)(intptr_t)false, 3, NULL);
    } else {
        xTaskCreate(service_task, "service_on", 8192, (void *)(intptr_t)true, 3, NULL);
    }
}

static void on_gps_click(void)
{
    gps_mode_t m = location_next_mode();
    ESP_LOGI(TAG, "GPS-режим: %s (маршрут=%d)", location_mode_text(),
             (int)location_is_route());

    /* Зажигаем иконку ТОЛЬКО на маршруте. Фиксированная точка и дефолт —
     * иконка притушена. */
    hud_view_set_gps_active(location_is_route());
    fatigue_set_coords(location_lat(), location_lon());
    (void)m;
}

static void on_zone_double(void)
{
    g_light_ui = !g_light_ui;
    ESP_LOGI(TAG, "макет: %s", g_light_ui ? "облегчённый" : "полный");

    if (bsp_display_lock(pdMS_TO_TICKS(500))) {
        lv_obj_t *scr = g_light_ui ? light_screen_get() : ui_mainScreen;
        if (scr != NULL) {
            lv_screen_load(scr);
        }
        bsp_display_unlock();
    }
}

/* Свежесть данных: 3 секунды без пакетов = устарели. */
#define DATA_STALE_MS 3000

/* Откуда взялось топливо/одометр в текущем цикле.
 * Мозг главный: если он прислал — якорь не вмешивается. */
static bool g_fuel_from_brain = false;
static bool g_odo_from_brain  = false;

/* Последнее ИЗВЕСТНОЕ значение бака/одометра от внешнего источника (роутер
 * или мозг) + время. Нужно потому, что пакет приходит раз в 250 мс, а тикер
 * крутится 100 мс: если брать «есть ли поле В ЭТОМ тике», то в промежутках
 * значение перебивалось якорем (бак мигал: появился и исчез). */
#define EXT_FUEL_TTL_MS   5000   /* считаем значение живым 5 секунд */

static float    g_ext_fuel_l     = 0.0f;
static int64_t  g_ext_fuel_us    = 0;
static uint32_t g_ext_odo_km     = 0;
static int64_t  g_ext_odo_us     = 0;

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
/*  Телеметрия -> состояние                                                  */
/* ------------------------------------------------------------------------- */

static void apply_telemetry(hud_state_t *st, const hud_telemetry_t *tel)
{
    /* От шлюза */
    if (tel->valid_speed) { st->speedValue = tel->speed_kmh; st->validSpeed = true; st->speedDirty = true; }
    if (tel->valid_rpm)   { st->rpmValue   = tel->rpm;       st->validRpm   = true; st->rpmDirty   = true; }
    if (tel->valid_coolant) { st->tempValue = tel->coolant_c; st->validTemp = true; st->tempDirty = true; }
    if (tel->valid_temp_outside) { st->outsideTempValue = tel->temp_outside_c; st->validOutsideTemp = true; }
    else { st->validOutsideTemp = false; }
    if (tel->valid_voltage) { st->batValue = tel->voltage_v; st->validBatt  = true; st->batDirty  = true; }
    if (tel->valid_maf)   { st->mafValue  = tel->maf_gs;     st->validMaf   = true; st->mafDirty   = true; }
    if (tel->valid_fuel_rate) { st->lphValue = tel->fuel_rate_lph; st->validLph = true; st->lphDirty = true; }
    if (tel->valid_fuel_l100_window) { st->l100kmValue = tel->fuel_l100_window; st->validL100 = true; }
    if (tel->valid_gear)  { st->gearValue = tel->gear; st->gearConfidence = tel->gear_confidence; st->validGear = true; }

    /* Топливо и одометр: источники правды — РОУТЕР (биты 34/35) и МОЗГ.
     * Приоритет к якорю: любой живой авторитетный источник главнее.
     * (Мозг после переделки перестанет слать свои odo/fuel — останется роутер.) */
    g_fuel_from_brain = tel->valid_fuel_level || tel->valid_fuel_in_tank;
    g_odo_from_brain  = tel->valid_odo_km;

    /* Запоминаем последнее известное — оно живёт дольше одного пакета. */
    if (tel->valid_fuel_in_tank) {
        g_ext_fuel_l  = tel->fuel_in_tank_l;
        g_ext_fuel_us = esp_timer_get_time();
    } else if (tel->valid_fuel_level) {
        g_ext_fuel_l  = tel->fuel_liters;
        g_ext_fuel_us = esp_timer_get_time();
    }
    if (tel->valid_odo_km) {
        g_ext_odo_km = tel->odo_km;
        g_ext_odo_us = esp_timer_get_time();
    }

    if (tel->valid_fuel_level)    { st->fuelValue = tel->fuel_liters;    st->validFuel = true; st->fuelDirty = true; }
    if (tel->valid_fuel_in_tank)  { st->fuelValue = tel->fuel_in_tank_l; st->validFuel = true; st->fuelDirty = true; }
    if (tel->valid_range_km)      { st->rangeValue = tel->range_km;      st->validRange = true; st->rangeDirty = true; }
    if (tel->valid_odo_km)        { st->odoKm = tel->odo_km;             st->validOdo = true;  st->odoDirty = true; }
    if (tel->valid_calib_active)  { st->calibActive = tel->calib_active; st->validCalibActive = true; }
    if (tel->valid_drive_mode) { st->driveMode = tel->drive_mode;  st->validDriveMode = true; }
    if (tel->valid_driving_style) { st->drivingStyle = tel->driving_style; st->validStyle = true; }
    if (tel->valid_volume)     { st->volume = tel->volume;         st->validVolume = true; }
    if (tel->valid_ambient_light) { st->ambientLightPct = tel->ambient_light_pct; st->validAmbient = true; }

    /* Счётчики и служебное */
    st->fuelConsumedMl = tel->fuel_consumed_ml;
    st->distanceM      = tel->distance_m;

    /* ---- Состояние движения: мотор, аварии, режимы ---- */
    {
        int rpm   = tel->valid_rpm ? tel->rpm : 0;
        int speed = tel->valid_speed ? tel->speed_kmh : 0;
        int temp  = tel->valid_coolant ? tel->coolant_c : 0;
        float batt = tel->valid_voltage ? tel->voltage_v : 0.0f;
        float fuel = st->validFuel ? st->fuelValue : 0.0f;

        drive_state_update(rpm, speed, temp, batt, fuel);
        sound_events_update(rpm, speed, temp, batt, fuel);

        /* Мозг дал режим — наша логика отключается. */
        if (tel->valid_drive_mode) {
            drive_state_set_brain_mode(tel->drive_mode);
        }
    }
    st->flags          = tel->flags;
    st->uptimeSec      = tel->timestamp;
    st->srcId          = tel->src_id;
}

/* ------------------------------------------------------------------------- */
/*  Якорь топлива -> состояние                                               */
/* ------------------------------------------------------------------------- */
/*
 * ВАЖНО: вызывается ВСЕГДА, независимо от свежести данных.
 * Якорь — абсолютная величина, он не зависит от шлюза. Раньше чтение
 * сидело внутри apply_telemetry(), которая не работает без сети,
 * поэтому введённые значения не появлялись на экране.
 *
 * Приоритет: мозг ГЛАВНЫЙ. Якорь подставляем только если поля мозга нет.
 */
/**
 * Топливо и одометр — ТОЛЬКО от роутера (или мозга, если он есть).
 *
 * Никакого локального счёта: математика топлива целиком в роутере, он
 * единственный владелец бака. HUD лишь показывает последнее полученное.
 * Нет пакета — нет данных: показываем прочерк, а не выдуманное значение.
 * (Раньше здесь был «якорь» — пережиток времён, когда HUD считал сам;
 *  он перебивал верные данные роутера и давал мигание бака.)
 */
static void sync_external_to_state(hud_state_t *st)
{
    /* Пакет приходит раз в 250 мс, а тикер крутится 100 мс. Держим
     * последнее известное значение, пока оно не устарело (TTL). */
    int64_t now_us = esp_timer_get_time();

    if (g_fuel_from_brain ||
        (g_ext_fuel_us != 0 && (now_us - g_ext_fuel_us) < EXT_FUEL_TTL_MS * 1000LL)) {
        st->fuelValue = g_ext_fuel_l;
        st->validFuel = true;
        st->fuelDirty = true;
    } else {
        /* Роутер молчит — честно «нет данных», а не ноль и не выдумка. */
        st->validFuel = false;
    }

    if (g_odo_from_brain ||
        (g_ext_odo_us != 0 && (now_us - g_ext_odo_us) < EXT_FUEL_TTL_MS * 1000LL)) {
        st->odoKm = g_ext_odo_km;
        st->validOdo = true;
        st->odoDirty = true;
    } else {
        st->validOdo = false;
    }
}

/* ------------------------------------------------------------------------- */
/*  Таймер приборки                                                          */
/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */
/*  Источник данных следует за сетью                                         */
/* ------------------------------------------------------------------------- */
/*
 * РАДИ ЧЕГО: раньше эмулятор включался при подключении к дому/работе,
 * но обратно на реальный UDP никто не переключал. Уехали из дома,
 * сели в машину — а приборка продолжала рисовать синтетику. Опасно:
 * подмена живых данных выглядит как настоящие.
 *
 * Теперь источник однозначно определяется сетью:
 *   Fiona-net (машина)      -> UDP, реальная телеметрия;
 *   дом / работа            -> эмулятор (машины рядом нет);
 *   хотспот или незнакомая  -> UDP, честная тишина.
 *
 * Переключаем ТОЛЬКО при смене режима, а не каждый тик.
 */
static void sync_data_source(void)
{
    const char *cur = wifi_manager_get_connected_ssid();
    bool networked = (cur != NULL && cur[0] != 0);

    data_source_mode_t want;
    if (networked && strcmp(cur, HUD_DATA_SSID) == 0) {
        /* Сеть машины — реальная телеметрия. */
        want = DATA_SOURCE_UDP;
    } else if (networked && g_manual_internet &&
               (strcmp(cur, HUD_HOME_SSID) == 0 || strcmp(cur, HUD_WORK_SSID) == 0)) {
        /* Эмулятор — ТОЛЬКО по клику на иконку Wi-Fi и в доме/на работе.
         * Если мы тут без клика (C6 сам вернулся) — честная тишина UDP. */
        want = DATA_SOURCE_SYNTH;
    } else {
        /* Всё остальное — UDP. Это ВАЖНО для повторного тапа по Wi-Fi:
         * второй тап снимает ручной режим, сети нет (мы отключились) —
         * эмуляция должна выключиться. Когда Fiona-net появится —
         * cur станет "Fiona-net", а UDP уже активен, данные пойдут сами. */
        want = DATA_SOURCE_UDP;
    }

    static data_source_mode_t s_last = DATA_SOURCE_UDP;
    if (want != s_last) {
        s_last = want;
        ESP_LOGI(TAG, "источник данных: %s (сеть \"%s\")",
                 want == DATA_SOURCE_SYNTH ? "эмулятор" : "udp",
                 networked ? cur : "(нет сети)");
        data_source_stop();
        data_source_start(want);
    }
}

/* Forward: объявлены ниже в файле. */
/* Forward: объявлены ниже в файле. */
static void maybe_fetch_weather(void);
static bool clock_sync_from_internet(void);

static void view_timer_cb(lv_timer_t *t)
{
    /* ---- Подтверждение прошивки после OTA ----
     * Загрузчик с rollback держит новый образ в PENDING_VERIFY. Если
     * приложение не пометит его валидным — следующий ребут вернёт
     * прошлый слот. Ждём 10 секунд успешной работы (интерфейс жив,
     * таймеры идут), затем помечаем. Привязываться к сети НЕЛЬЗЯ:
     * роутер может быть выключен, и тогда хорошая прошивка откатится. */
    {
        static int64_t s_ota_verify_us = 0;
        static bool    s_ota_verified  = false;

        if (!s_ota_verified) {
            if (s_ota_verify_us == 0) {
                s_ota_verify_us = esp_timer_get_time();
            } else if ((esp_timer_get_time() - s_ota_verify_us) >= 10LL * 1000000LL) {
                s_ota_verified = true;   /* один раз */
                ota_mark_running_valid();
            }
        }
    }

    (void)t;

    /* Сервисный режим: экран заморожен, приборку не трогаем —
     * статусную строку держит service_task. */
    if (g_service_mode) {
        return;
    }

    /* Экран логов обновляем раз в секунду — чаще незачем, а на SD
     * каждая строка стоит денег. */
    {
        static int64_t s_logs_last_us = 0;
        int64_t now_us = esp_timer_get_time();
        if (now_us - s_logs_last_us >= 1000000LL) {
            s_logs_last_us = now_us;
            logs_screen_update();
        }
    }

    /* Часы обновляются всегда: время не зависит от данных. */
    hud_view_set_time_valid(g_time_valid);

    uint32_t age  = data_source_get_age_ms();
    uint32_t pkts = data_source_get_packet_count();
    uint32_t errs = data_source_get_parse_errors();

    bool stale = (age > DATA_STALE_MS);
    g_state.dataStale = stale;

    /* События связи — в лог поездок. */
    {
        static bool prev_stale = false;
        if (stale && !prev_stale) {
            triplog_event("связь потеряна");
        } else if (!stale && prev_stale) {
            triplog_event("связь восстановлена");
        }
        prev_stale = stale;
    }

    /* ---- Погода: обновляем, когда экран погас и мы в интернет-сети ----
     * Экран погас (машина стоит) -> пробуем обновить раз в 10 минут;
     * реальный HTTP уйдёт раз в час (кэш weather_fresh). В Fiona-net
     * не трогаем — там нет интернета. */
    {
        static bool s_last_off = false;
        static int64_t s_last_weather_try_us = 0;
        bool off = backlight_is_off();
        int64_t now_us = esp_timer_get_time();
        if (off && !s_last_off) {
            s_last_weather_try_us = now_us;
        }
        s_last_off = off;
        if (off && now_us - s_last_weather_try_us >= 600LL * 1000000LL) {
            s_last_weather_try_us = now_us;
            const char *curw = wifi_manager_get_connected_ssid();
            bool in_car = (curw[0] != 0 && strcmp(curw, HUD_DATA_SSID) == 0);
            if (!in_car) {
                maybe_fetch_weather();
            }
        }

        /* Постфактум: экран погас, а чек за заправку ещё не забрали. */
        static bool s_late_checked = false;
        if (off && !s_late_checked && refuel_flow_is_pending()) {
            s_late_checked = true;
            xTaskCreate(refuel_button_task, "refuel_late", 8192, NULL, 2, NULL);
        }
        if (!off) {
            s_late_checked = false;
        }
    }

    /* ---- Состояние сети ----
     * Сеть машины (Fiona-net) -> нижний левый индикатор.
     * Домашняя/хотспот/мозг   -> верхний левый.
     */
    char ssid[33] = "";
    wifi_manager_get_ssid(ssid, sizeof(ssid));
    bool wifi_up = (wifi_manager_get_state() == WIFI_STATE_CONNECTED);
    bool car_net = wifi_up && (strcmp(ssid, HUD_DATA_SSID) == 0);

    /* Верхний левый (WiFi-иконка) — ТОЛЬКО наличие WiFi/интернета.
     * Нижний левый (ESP-иконка) — связь с МОЗГОМ, 3 состояния:
     *   не видели / данные свежие / мозг пропал-мигает. */
    hud_view_set_external_link(wifi_up && !car_net);
    hud_view_tick_brain(data_source_brain_seen(), data_source_get_brain_age_ms());

    /* Источник данных держим в соответствии с сетью. */
    sync_data_source();

    /* Статусная строка: приоритет — авария машины, затем усталость,
     * затем сеть. Строка всегда говорит, ЧТО не так: кот только цвет,
     * а текст различает перегрев и усталость. */
    fatigue_level_t flv = fatigue_level();

    if (drive_state_has_alarm()) {
        const char *a = drive_state_alarm_temp() ? "ПЕРЕГРЕВ"
                      : drive_state_alarm_batt() ? "БАТАРЕЯ РАЗРЯЖЕНА"
                      :                            "ТОПЛИВО КРИТИЧНО";
        hud_view_set_status(a, g_state.colorRed);
    } else if (flv >= FATIGUE_DEMAND) {
        hud_view_set_status("ТРЕБУЕМ ОСТАНОВКУ: усталость, нужен отдых",
                            0xFF3333);
    } else if (flv >= FATIGUE_STOP) {
        hud_view_set_status("Требую остановиться: усталость", 0xFF3333);
    } else if (flv >= FATIGUE_REST) {
        hud_view_set_status("Пора передохнуть и размяться", 0xFFFF00);
    } else {
        char status[64];
        if (stale) {
            if (pkts == 0) {
                snprintf(status, sizeof(status), "нет данных");
            } else {
                snprintf(status, sizeof(status), "нет данных %lus",
                         (unsigned long)(age / 1000));
            }
            hud_view_set_status(status, g_state.colorRed);
        } else if (errs > 0 && errs * 10 > pkts) {
            snprintf(status, sizeof(status), "ошибки данных");
            hud_view_set_status(status, g_state.colorYellow);
        } else {
            snprintf(status, sizeof(status), "Fiona-net");
            hud_view_set_status(status, g_state.colorGreen);
        }
    }

    /* Свежие данные -> обновляем значения из потока. */
    g_fuel_from_brain = false;
    g_odo_from_brain  = false;

    hud_telemetry_t tel;
    if (!stale && data_source_get(&tel)) {
        apply_telemetry(&g_state, &tel);
    }

    /* Якорь применяем ВСЕГДА: топливо и одометр не зависят от сети. */
    sync_external_to_state(&g_state);

    /* ---- Запас хода ----
     * км = литры × 100 / (л/100). Расход берём по приоритету:
     *   1. окно от роутера (последние километры) — самое честное;
     *   2. средний за текущую поездку — если окна ещё нет;
     *   3. 12 л/100 — осторожный дефолт (город, зима).
     *
     * Раньше дефолт был 10 л/100 и запас получался оптимистичным:
     * при баке 38 л это 380 км, хотя в городе реально ~300. */
    {
        int range_km = 0;
        bool range_ok = false;

        if (g_state.validFuel && g_state.fuelValue > 0.5f) {
            float l100 = 0.0f;
            const char *src = "?";

            if (g_state.validL100 && g_state.l100kmValue > 0.5f) {
                l100 = g_state.l100kmValue;
                src = "окно";
            } else {
                /* Нет окна — берём средний за поездку. */
                trip_stats_t ts;
                trip_get_stats(&ts);
                if (ts.valid && ts.l100 > 0.5f && ts.l100 < 40.0f) {
                    l100 = ts.l100;
                    src = "поездка";
                }
            }

            if (l100 <= 0.5f) {
                l100 = 12.0f;   /* осторожный дефолт */
                src = "дефолт";
            }

            range_km = (int)(g_state.fuelValue * 100.0f / l100);
            range_ok = true;

            /* Диагностика раз в минуту: откуда взялся расход. */
            static int64_t s_range_log_us = 0;
            int64_t now_us = esp_timer_get_time();
            if (now_us - s_range_log_us > 60LL * 1000000LL) {
                s_range_log_us = now_us;
                ESP_LOGI(TAG, "запас: %.1f л / %.1f л/100 (%s) = %d км",
                         (double)g_state.fuelValue, (double)l100, src, range_km);
            }
        }
        hud_view_set_range(range_km, range_ok);
    }

    /* ---- Коты: персонаж по состоянию машины ----
     * Мотор молчит -> котов нет (животное зря не мучаем).
     * Иначе: авария -> красный, трасса -> бирюзовый, пробка -> жёлтый, норма -> зелёный.
     */
    cat_state_t cat = drive_state_get_cat();

    /* Усталость докрашивает кота в красный (авария уже красная и так). */
    if (flv >= FATIGUE_STOP) {
        cat = CAT_ALARM;
    }

    bool cat_on = (cat != CAT_NONE);

    /* «ТРЕБУЕМ ОСТАНОВКУ» — кот мигает, 1 Гц. */
    static bool s_blink = false;
    static uint32_t s_blink_ms = 0;
    if (flv >= FATIGUE_DEMAND && cat_on) {
        uint32_t now = lv_tick_get();
        if (now - s_blink_ms >= 500) {
            s_blink_ms = now;
            s_blink = !s_blink;
        }
        cat_on = s_blink;
    } else {
        s_blink = false;
        s_blink_ms = 0;
    }

    /* Индикатор магистрали: 100+ км/ч дольше 2 минут.
     * Логику считает drive_state (s_hw_active), здесь только картинка. */
    hud_view_set_highway(drive_state_is_highway_speed());

    hud_view_set_cat_visible(cat_on);
    if (cat_on) {
        hud_view_set_cat_mode((uint8_t)cat);
    }
    light_screen_set_cat_visible(cat_on);
    if (cat_on) {
        light_screen_set_cat_mode((uint8_t)cat);
    }

    /* ---- Усталость и точка маршрута ---- */
    {
        int spd = g_state.validSpeed ? g_state.speedValue : 0;
        int rpm = g_state.validRpm ? g_state.rpmValue : 0;
        bool engine = (rpm > 650);
        bool moving = (spd >= 3);

        fatigue_tick(moving, engine);

        /* Наблюдаемость модели: уровень и накопленное время. */
        {
            static fatigue_level_t last_lvl = FATIGUE_NONE;
            static int64_t last_log_us = 0;
            fatigue_level_t lvl = fatigue_level();
            int64_t now_us = esp_timer_get_time();

            if (lvl != last_lvl) {
                static const char *names[] = {"нет", "передохнуть", "стоп", "ТРЕБУЕМ СТОП"};
                ESP_LOGW(TAG, "усталость: %.2f ч -> уровень «%s» (%s)",
                         fatigue_hours(), names[lvl],
                         fatigue_is_uncomfortable() ? "некомфортно" : "комфортно");
                last_lvl = lvl;
            }
            if ((now_us - last_log_us) > 300LL * 1000000LL) {
                last_log_us = now_us;
                ESP_LOGI(TAG, "усталость: %.2f ч, %s, точка: %s, %lu км",
                         fatigue_hours(),
                         fatigue_is_uncomfortable() ? "некомфортно" : "комфортно",
                         location_point_name(location_current_point()),
                         (unsigned long)location_trip_km());
            }
        }
        location_update(g_state.distanceM,
                        backlight_is_off(),
                        !engine);

        /* Лог поездок: только снимок, запись на карту — в своей задаче. */
        {
            triplog_sample_t ts = {
                .speed     = spd,
                .rpm       = rpm,
                .coolant_c = g_state.validTemp ? g_state.tempValue : 0,
                .outside_c = g_state.validOutsideTemp ? g_state.outsideTempValue : 0,
                .voltage   = g_state.validBatt ? g_state.batValue : 0.0f,
                .fuel_l    = g_state.validFuel ? g_state.fuelValue : 0.0f,
                .lph       = g_state.validLph ? g_state.lphValue : 0.0f,
                .l100      = g_state.validL100 ? g_state.l100kmValue : 0.0f,
                .odo_km    = g_state.odoKm,
                .mode      = drive_state_get_mode(),
                .engine    = engine,
            };
            triplog_feed(&ts);
        }

        /* Учёт поездки: дельты монотонных счётчиков роутера.
         * Состояние в NVS — переживает перезагрузку HUD. */
        /* Достоверность счётчиков НЕ зависит от бака и одометра:
         * fuel_consumed_ml и distance_m — независимые монотонные счётчики,
         * они растут от расхода и скорости. Бак может быть не инициализирован
         * (в эмуляции роутера — всегда), одометр не введён — а счётчики
         * при этом живые. Признак достоверности: пакеты свежие. */
        trip_tick(engine, spd, g_state.fuelConsumedMl, g_state.distanceM,
                  data_source_get_age_ms() < DATA_STALE_MS);

        /* ---- Индикатор усталости (справа, зеркально ОЖ) ----
         * Шкала — накопленные часы до порога DEMAND текущих условий
         * (9 ч комфортно / 5 ч некомфортно), заполняется плавно по
         * минутам. Цвет — по уровню. Подпись — время поездки H:MM.
         * На DEMAND (время превышено) мигаем 1 Гц. */
        {
            float limit = fatigue_demand_hours();
            float ratio = (limit > 0.5f) ? (fatigue_hours() / limit) : 0.0f;
            if (ratio < 0.0f) ratio = 0.0f;
            if (ratio > 1.0f) ratio = 1.0f;

            uint32_t col;
            if (flv >= FATIGUE_DEMAND)      col = g_state.colorRed;
            else if (flv >= FATIGUE_STOP)   col = g_state.colorOrange;
            else if (flv >= FATIGUE_REST)   col = g_state.colorYellow;
            else                            col = g_state.colorGreen;

            uint32_t trip_sec = 0;
            trip_stats_t fts;
            trip_get_stats(&fts);
            if (fts.valid) {
                trip_sec = fts.duration_sec;
            }

            bool show = true;
            if (flv >= FATIGUE_DEMAND) {
                static uint32_t s_fat_blink_ms = 0;
                static bool s_fat_blink = false;
                uint32_t now_ms = lv_tick_get();
                if (now_ms - s_fat_blink_ms >= 500) {
                    s_fat_blink_ms = now_ms;
                    s_fat_blink = !s_fat_blink;
                }
                show = s_fat_blink;
            }

            fiona_set_fatigue(ratio, col, trip_sec, show);
        }

        /* Шторка поездки обновляем раз в секунду, пока видна. */
        {
            static int64_t s_trip_ui_us = 0;
            int64_t now_us = esp_timer_get_time();
            if (now_us - s_trip_ui_us >= 1000000LL) {
                s_trip_ui_us = now_us;
                trip_curtain_update();
            }
        }

        /* Координаты меняем только при смене точки, не каждый тик. */
        {
            static int last_pt = -1;
            int pt = location_current_point();
            if (pt != last_pt) {
                last_pt = pt;
                fatigue_set_coords(location_lat(), location_lon());
            }
        }

        /* Метка: 10 секунд город/маршрут, 10 секунд погода. */
        static uint32_t s_last_phase_ms = 0;
        static bool s_weather_phase = false;
        uint32_t now_ms = lv_tick_get();
        if (now_ms - s_last_phase_ms >= 10000) {
            s_last_phase_ms = now_ms;
            s_weather_phase = !s_weather_phase;
        }

        const weather_t *w = weather_get();

        if (!s_weather_phase || !w->valid) {
            /* Первая фаза, либо погоды ещё нет — держим город/маршрут. */
            hud_view_set_indication(location_mode_text(), 0x00FF00);
        } else {
            /* Вторая фаза: имя точки + погода.
             * Цвет: зелёный в норме, жёлтый при осадках, красный при гололёде. */
            char wbuf[128];
            char wtxt[80];
            weather_text(wtxt, sizeof(wtxt));
            snprintf(wbuf, sizeof(wbuf), "%s: %s",
                     location_point_name(location_current_point()), wtxt);

            uint32_t col = 0x00FF00;
            if (w->ice)              col = 0xFF3333;
            else if (w->precipitation) col = 0xFFFF00;

            hud_view_set_indication(wbuf, col);
        }

        /* Погода влияет на модель усталости. */
        fatigue_set_weather(w->precipitation, w->ice);
    }

    /* ---- Облегчённый экран ---- */
    if (g_light_ui) {
        light_screen_update(
            g_state.validSpeed ? g_state.speedValue : 0,
            g_state.validRpm ? g_state.rpmValue : 0,
            (int)g_state.odoKm,
            g_state.validLph ? g_state.lphValue : 0.0f,
            g_state.validL100 ? g_state.l100kmValue : 0.0f,
            g_state.validFuel ? g_state.fuelValue : 0.0f,
            g_state.validTemp ? g_state.tempValue : 0,
            g_state.validOutsideTemp ? g_state.outsideTempValue : 0,
            !stale);
    }

    /* Отложенная UDP-команда: сеть появилась — отправляем. */
    udp_cmd_flush_pending();

    /* Приборка рисуется всегда: часы тикают, цифры либо свежие,
     * либо серые (цвет решают hud_color_*). */
    hud_view_update(&g_state);

    /* Левое инфополе, строка 2: идёт ли калибровка полного бака.
     * Флаг приходит в пакете 0xAA (бит 36). Нет стрима — строку не трогаем. */
    if (g_state.validCalibActive) {
        fiona_set_info_left_line(2, g_state.calibActive ? "Калибровка идёт" : "");
    }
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
/*  Время: RTC как хозяин, NTP только при недостоверности                    */
/* ------------------------------------------------------------------------- */

/**
 * Прочитать RTC и, если время достоверно, поставить системные часы.
 * Возвращает true, если системное время установлено.
 */
static bool clock_init_from_rtc(void)
{
    /* Часовой пояс выставляем ДО любых localtime(). Москва UTC+3. */
    setenv("TZ", "MSK-3", 1);
    tzset();

    esp_err_t err = rtc_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RTC недоступен: %s", esp_err_to_name(err));
        return false;
    }

    rtc_time_t rt;
    err = rtc_read(&rt);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RTC не читается: %s", esp_err_to_name(err));
        return false;
    }

    if (!rt.valid) {
        ESP_LOGW(TAG, "RTC недостоверен (OSF или поля вне диапазона)");
        return false;
    }

    struct tm tm_set = {0};
    tm_set.tm_year = rt.year - 1900;
    tm_set.tm_mon  = rt.mon - 1;
    tm_set.tm_mday = rt.day;
    tm_set.tm_hour = rt.hour;
    tm_set.tm_min  = rt.min;
    tm_set.tm_sec  = rt.sec;

    time_t t = mktime(&tm_set);
    if (t <= 0) {
        ESP_LOGW(TAG, "mktime вернул %ld — время не установлено", (long)t);
        return false;
    }

    struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
    settimeofday(&tv, NULL);

    ESP_LOGI(TAG, "системное время от RTC: %04d-%02d-%02d %02d:%02d:%02d",
             rt.year, rt.mon, rt.day, rt.hour, rt.min, rt.sec);
    return true;
}

/**
 * Найти сеть с интернетом и синхронизировать время.
 * Порядок: домашняя сеть, затем хотспот в машине.
 * Время пишется в RTC, чтобы следующий старт был мгновенным.
 */
static bool clock_sync_from_internet(void)
{
    for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
        const char *ssid = HUD_INET_NETS[i][0];
        const char *pass = HUD_INET_NETS[i][1];

        ESP_LOGI(TAG, "NTP: пробую сеть \"%s\"...", ssid);
        if (bsp_display_lock(pdMS_TO_TICKS(1000))) {
            set_row(s_lbl_wifi, ssid, COL_WARN);
            bsp_display_unlock();
        }

        /* Сети времени НЕ восстанавливаем: пропала — идём дальше. */
        esp_err_t err = wifi_manager_connect_ex(ssid, pass, 20000, false);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "NTP: \"%s\" не найдена (%s)", ssid, esp_err_to_name(err));
            wifi_manager_disconnect();
            continue;
        }

        char ip[16];
        wifi_manager_get_ip(ip, sizeof(ip));
        ESP_LOGI(TAG, "NTP: \"%s\" подключена, ip=%s", ssid, ip);

        if (ntp_sync_now(20000) == ESP_OK) {
            ESP_LOGI(TAG, "NTP: время синхронизировано и записано в RTC");
            wifi_manager_disconnect();
            g_time_valid = true;
            return true;
        }

        ESP_LOGW(TAG, "NTP: синхронизация не удалась в \"%s\"", ssid);
        wifi_manager_disconnect();
    }

    ESP_LOGW(TAG, "NTP: ни одна сеть не дала времени — часы будут без времени");
    return false;
}

/* ------------------------------------------------------------------------- */
/*  Сеть: фоновый старт                                                      */
/* ------------------------------------------------------------------------- */
/*
 * Вынесено из app_main: сеть может отсутствовать, а экран должен быть живым
 * сразу. Порядок:
 *   1. если время недостоверно — ищем сеть с интернетом (домашняя, хотспот);
 *   2. подключаемся к сети ДАННЫХ (Fiona-net) — с авто-переподключением;
 *   3. если её нет в эфире — не долбимся, esp_hosted этого не любит.
 */
static bool ap_list_has(const wifi_ap_record_t *recs, uint16_t n, const char *ssid)
{
    for (uint16_t i = 0; i < n; i++) {
        if (strcmp((const char *)recs[i].ssid, ssid) == 0) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/*  Автозаправка: чек с домашнего сервера (HP) -> роутер                     */
/* ------------------------------------------------------------------------- */
/*
 * Чек приходит с HP (46.32.72.79:8506). HUD — посредник:
 *   GET /v1/fuel/latest -> version изменился -> POST /api/refuel роутеру.
 * Роутер — владелец бака; HUD только передаёт факт, как из шторки.
 * В машине (Fiona-net) HP недоступен — опрашиваем только в интернет-сети.
 * Автозаправка НИКОГДА не помечает полный бак: калибровка — только
 * ручной ввод. Чек только добавляет литры.
 */

#define AUTO_REFUEL_POLL_MS   (10 * 60 * 1000)
#define REFUEL_NVS_NS         "hud"
#define REFUEL_NVS_VER        "refuel_ver"

static int32_t s_refuel_seen_version = 0;
static float   s_refuel_price_per_l  = 0.0f;

static esp_err_t refuel_version_load(void)
{
    nvs_handle_t h;
    if (nvs_open(REFUEL_NVS_NS, NVS_READONLY, &h) != ESP_OK) return ESP_FAIL;
    int32_t v = 0;
    esp_err_t e = nvs_get_i32(h, REFUEL_NVS_VER, &v);
    if (e == ESP_OK) s_refuel_seen_version = v;
    nvs_close(h);
    return e;
}

static void refuel_version_save(int32_t v)
{
    nvs_handle_t h;
    if (nvs_open(REFUEL_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, REFUEL_NVS_VER, v);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* GET чека с HP. Возвращает ESP_OK; NOT_FOUND — свежих нет. */
static esp_err_t refuel_fetch_latest(int32_t *out_version, float *out_liters)
{
    /* Адрес берём из ui_config.json (ключ REFUEL_URL) КАЖДЫЙ раз —
     * правка на карте подхватывается без перезагрузки. Нет ключа/файла —
     * используется дефолт из ui_config.h. */
    static char url[160];
    if (ui_config_get_refuel_url(url, sizeof(url)) != ESP_OK) {
        ESP_LOGI(TAG, "[refuel] адрес сервера: дефолтный");
    } else {
        ESP_LOGI(TAG, "[refuel] адрес сервера: из ui_config.json");
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 8000,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (cli == NULL) return ESP_FAIL;

    char resp[512] = {0};
    esp_http_client_set_user_data(cli, resp);

    esp_err_t err = esp_http_client_perform(cli);
    int status = esp_http_client_get_status_code(cli);
    esp_http_client_cleanup(cli);

    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "[refuel] HP ответил %d (%s)", status, esp_err_to_name(err));
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(resp);
    if (root == NULL) {
        ESP_LOGW(TAG, "[refuel] кривой JSON от HP");
        return ESP_FAIL;
    }

    cJSON *v   = cJSON_GetObjectItem(root, "version");
    cJSON *e   = cJSON_GetObjectItem(root, "empty");
    cJSON *lit = cJSON_GetObjectItem(root, "liters");
    cJSON *p   = cJSON_GetObjectItem(root, "price_per_l");

    int32_t version = cJSON_IsNumber(v) ? (int32_t)v->valuedouble : 0;
    float liters = cJSON_IsNumber(lit) ? (float)lit->valuedouble : 0.0f;
    float price  = cJSON_IsNumber(p)  ? (float)p->valuedouble  : 0.0f;
    bool empty = cJSON_IsTrue(e) == 1;
    cJSON_Delete(root);

    if (empty || version <= 0 || liters <= 0.0f) {
        ESP_LOGI(TAG, "[refuel] свежих чеков нет (version=%ld)", (long)version);
        return ESP_ERR_NOT_FOUND;
    }

    *out_version = version;
    *out_liters  = liters;
    if (price > 0.0f) s_refuel_price_per_l = price;
    ESP_LOGI(TAG, "[refuel] чек: version=%ld liters=%.2f price=%.2f",
             (long)version, liters, price);
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/*  Забор чека: по кнопке «ЗАПРАВИЛСЯ» и постфактум при гашении экрана      */
/* ------------------------------------------------------------------------- */
/*
 * Молчаливого фонового опроса больше нет (согласовано 2026-12-12):
 * чек забираем ТОЛЬКО по явному событию.
 *
 *   кнопка «ЗАПРАВИЛСЯ» -> уходим в интернет-сеть, GET latest.json
 *       чек есть  -> применяем (refuel_flow_on_receipt)
 *       чека нет  -> занимаем из виртуальной канистры (+20 л роутеру)
 *   гашение экрана + есть pending -> пробуем ещё раз (постфактум)
 */

/* Забрать чек и применить. Возвращает true, если чек получен и применён. */
static bool refuel_try_fetch(float current_fuel_l)
{
    int32_t version = 0;
    float liters = 0.0f;
    if (refuel_fetch_latest(&version, &liters) != ESP_OK) {
        return false;
    }
    if (s_refuel_seen_version == version) {
        ESP_LOGI(TAG, "[refuel] свежего чека нет (version %ld не изменился)",
                 (long)version);
        return false;
    }

    /* ---- ЗАЩИТА ОТ ДУБЛЕЙ ----
     * Номер чека хранится в NVS. Если NVS обнулится (перепрошивка, сбой),
     * приложение применит тот же чек заново и нальёт в бак лишние литры.
     * Журнал на карте переживает сброс NVS: ищем номер в нём. */
    if (refuel_log_has_version(version)) {
        ESP_LOGW(TAG, "[refuel] чек %ld уже в журнале — пропускаю, "
                      "восстанавливаю номер в NVS", (long)version);
        refuel_version_save(version);
        s_refuel_seen_version = version;
        return false;
    }

    esp_err_t err = refuel_flow_on_receipt(liters, current_fuel_l);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[refuel] чек %ld не применён: %s",
                 (long)version, esp_err_to_name(err));
        return false;
    }

    refuel_version_save(version);
    s_refuel_seen_version = version;
    if (s_refuel_price_per_l > 0.0f) {
        g_state.fuelPrice = s_refuel_price_per_l;
        trip_set_fuel_price(s_refuel_price_per_l);
        ESP_LOGI(TAG, "[refuel] цена топлива: %.2f руб/л", s_refuel_price_per_l);
    }
    char ev[96];
    snprintf(ev, sizeof(ev), "заправка по чеку %.2f л", liters);
    triplog_event(ev);

    /* Журнал на карте: история + защита от дублей после сброса NVS.
     * АЗС в чеке пока не приходит — задел на будущее. */
    {
        uint32_t odo_km = 0;
        if (g_state.validOdo) {
            odo_km = g_state.odoKm;
        }
        refuel_log_add(version, liters, s_refuel_price_per_l, "", false, odo_km);
    }

    ESP_LOGI(TAG, "[refuel] чек %.2f л применён (version %ld)", liters, (long)version);
    return true;
}

/* Переключиться в интернет, выполнить fn, вернуться в сеть машины. */
static void refuel_in_internet(void (*fn)(void))
{
    const char *cur = wifi_manager_get_connected_ssid();
    bool was_in_car = (cur[0] != 0 && strcmp(cur, HUD_DATA_SSID) == 0);

    if (was_in_car) {
        ESP_LOGI(TAG, "[refuel] ухожу из Fiona-net за чеком");
        wifi_manager_disconnect();
        vTaskDelay(pdMS_TO_TICKS(2000));

        static wifi_ap_record_t recs[32];
        uint16_t n = 0;
        bool ok = false;
        if (wifi_manager_scan_all(recs, 32, &n)) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
                if (ap_list_has(recs, n, HUD_INET_NETS[i][0])) {
                    ESP_LOGI(TAG, "[refuel] подключаюсь к \"%s\"",
                             HUD_INET_NETS[i][0]);
                    if (wifi_manager_connect_ex(HUD_INET_NETS[i][0],
                                                HUD_INET_NETS[i][1],
                                                15000, false) == ESP_OK) {
                        ok = true;
                        break;
                    }
                }
            }
        }
        if (!ok) {
            ESP_LOGW(TAG, "[refuel] интернет-сетей нет — заберём позже");
        }
    }

    fn();

    if (was_in_car) {
        ESP_LOGI(TAG, "[refuel] возвращаюсь в Fiona-net");
        wifi_manager_disconnect();
        vTaskDelay(pdMS_TO_TICKS(2000));
        wifi_manager_connect_ex(HUD_DATA_SSID, HUD_DATA_PASS, 15000, true);
    }
}

/* Результат последней попытки забора (для задачи кнопки). */
static volatile bool s_fetch_ok = false;

static void refuel_do_fetch(void)
{
    s_fetch_ok = refuel_try_fetch(g_state.validFuel ? g_state.fuelValue : 0.0f);
}

/* Кнопка «ЗАПРАВИЛСЯ» (в отдельной задаче — Wi-Fi не в LVGL). */
static void refuel_button_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "[refuel] нажата кнопка ЗАПРАВИЛСЯ");

    /* Заём уже есть (постфактум-попытка) — только пытаемся забрать чек. */
    bool already_pending = refuel_flow_is_pending();

    s_fetch_ok = false;
    refuel_in_internet(refuel_do_fetch);

    /* Чек не пришёл и заёма ещё нет — занимаем из канистры. */
    if (!s_fetch_ok && !already_pending && refuel_flow_canister_l() > 0.5f) {
        if (refuel_flow_take_from_canister() == ESP_OK) {
            ESP_LOGI(TAG, "[refuel] чека нет — заняли %.1f л из канистры",
                     REFUEL_CANISTER_L);
        }
    } else if (s_fetch_ok) {
        ESP_LOGI(TAG, "[refuel] чек получен и применён");
    } else {
        ESP_LOGI(TAG, "[refuel] чека пока нет, заём уже был — ждём дальше");
    }

    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/*  Погода с оглядкой                                                         */
/* ------------------------------------------------------------------------- */
/*
 * РАДИ ЧЕГО:
 *   1) HTTP-запрос по слабому соединению роняет SDIO-линк к C6
 *      (H_SDIO_DRV: Unrecoverable host sdio state) — это видели в логе.
 *      При RSSI слабее -70 дБм не трогаем сеть вообще.
 *   2) Кэш в NVS живёт до часа: незачем долбить сервис на каждом
 *      включении, если погода уже свежая.
 */
#define WEATHER_MIN_RSSI_DBM  (-70)
#define WEATHER_CACHE_FRESH_S 3600

static void maybe_fetch_weather(void)
{
    if (weather_fresh(WEATHER_CACHE_FRESH_S)) {
        ESP_LOGI(TAG, "[net] погода из кэша (свежая)");
        return;
    }

    int8_t rssi = wifi_manager_get_rssi();
    if (rssi < WEATHER_MIN_RSSI_DBM) {
        ESP_LOGW(TAG, "[net] сигнал слабый (%d дБм) — погоду не запрашиваю",
                 rssi);
        return;
    }

    ESP_LOGI(TAG, "[net] запрашиваю погоду...");
    if (weather_fetch(location_lat(), location_lon()) == ESP_OK) {
        const weather_t *w = weather_get();
        fatigue_set_weather(w->precipitation, w->ice);
    }
}

/* Уже подключены к этой сети? (C6 мог сам вернуться к прошлой.) */
static bool net_already_in(const char *ssid)
{
    const char *cur = wifi_manager_get_connected_ssid();
    return (cur[0] != 0 && strcmp(cur, ssid) == 0);
}

static void net_boot_task(void *arg)
{
    (void)arg;

    const int START_MAX_ATTEMPTS = 3;
    static wifi_ap_record_t recs[32];
    uint16_t n = 0;
    bool scanned = false;

    /* Сервисный режим (FTP) — сеть наша, не мешаем. */
    if (g_service_mode) {
        ESP_LOGI(TAG, "[net] сервисный режим — сетевой старт не нужен");
        vTaskDelete(NULL);
        return;
    }

    /* ---- Скан ОДИН раз (перезапуск станции на каждый скан ломал C6) ---- */
    for (int a = 1; a <= START_MAX_ATTEMPTS; a++) {
        if (g_service_mode) { vTaskDelete(NULL); return; }
        ESP_LOGI(TAG, "[net] скан, попытка %d/%d", a, START_MAX_ATTEMPTS);
        scanned = wifi_manager_scan_all(recs, 32, &n);
        /* ПАУЗА 3 сек: после любой операции с wifi/C6 перед следующим
         * действием — иначе C6 2.3.0 отбивает connect кодом 201. */
        vTaskDelay(pdMS_TO_TICKS(3000));
        if (scanned) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    if (!scanned) {
        ESP_LOGW(TAG, "[net] скан не удался совсем — пробую наугад");
    }

    /* ---- ВАЖНО: C6 сам мог вернуться к прошлой сети ----
     * Если у нас уже есть рабочее соединение — НЕ убиваем его повторным
     * «подключением». Именно это случилось: модуль сам встал в сеть
     * (IP 10.0.0.102), а мой connect_ex оборвал его и не вернул.
     */
    const char *cur = wifi_manager_get_connected_ssid();
    bool already = cur[0] != 0;

    if (already) {
        ESP_LOGI(TAG, "[net] уже подключены к \"%s\" — не трогаю", cur);

        if (strcmp(cur, HUD_DATA_SSID) == 0) {
            /* Уже в сети машины — это тоже готовность: ставим флаг,
             * иначе стартовый звук будет ждать зря (ветка выходит раньше). */
            g_car_net_ready = true;
            ESP_LOGI(TAG, "[net] это сеть машины — старт завершён, звук разблокирован");
            vTaskDelete(NULL);
            return;
        }

        /* В интернет-сети: берём время и погоду. */
        if (!g_time_valid) {
            ESP_LOGI(TAG, "[net] синхронизирую время");
            clock_sync_from_internet();
        }
        maybe_fetch_weather();

        /* ВАЖНО: время и погода взяты — возвращаемся к машине ВСЕГДА.
         * Эмулятор НЕ включаем автоматически: только по ручному клику
         * на иконку Wi-Fi (см. on_wifi_click). */
        ESP_LOGI(TAG, "[net] возвращаюсь к сети машины");
        wifi_manager_disconnect();
        vTaskDelay(pdMS_TO_TICKS(3000));   /* пауза после wifi-операции */
        goto data_part;
    }

    /* ---- Не подключены: выбираем интернет по приоритету ---- */
    {
        int inet_idx = -1;
        for (int i = 0; i < HUD_INET_NET_COUNT; i++) {
            if (ap_list_has(recs, n, HUD_INET_NETS[i][0])) {
                inet_idx = i;
                break;
            }
        }

        if (inet_idx >= 0) {
            const char *ssid = HUD_INET_NETS[inet_idx][0];
            const char *pass = HUD_INET_NETS[inet_idx][1];

            esp_err_t err = ESP_ERR_TIMEOUT;
            /* 3 попытки подключения с паузами 5 сек: C6 2.3.0 часто не
             * берёт сеть с первого раза (голодный 201 NO_AP_FOUND). */
            for (int attempt = 1; attempt <= 3; attempt++) {
                if (g_service_mode) { vTaskDelete(NULL); return; }
                ESP_LOGI(TAG, "[net] интернет: попытка %d/3 \"%s\"", attempt, ssid);
                err = wifi_manager_connect_ex(ssid, pass, 15000, false);
                if (err == ESP_OK) {
                    break;
                }
                ESP_LOGW(TAG, "[net] \"%s\" не поддалась (%s) — повтор через 5 с",
                         ssid, esp_err_to_name(err));
                wifi_manager_disconnect();
                vTaskDelay(pdMS_TO_TICKS(5000));
            }
            vTaskDelay(pdMS_TO_TICKS(3000));

            if (err != ESP_OK) {
                ESP_LOGW(TAG, "[net] интернет-сеть не взялась за 3 попытки");
                goto data_part;
            }

            if (!g_time_valid) {
                ESP_LOGI(TAG, "[net] синхронизирую время");
                clock_sync_from_internet();
            }
            ESP_LOGI(TAG, "[net] запрашиваю погоду...");
            if (weather_fetch(location_lat(), location_lon()) == ESP_OK) {
                const weather_t *w = weather_get();
                fatigue_set_weather(w->precipitation, w->ice);
            }

            /* Время и погода взяты — идём к машине. Эмулятор — только кликом. */
            ESP_LOGI(TAG, "[net] возвращаюсь к сети машины");
            wifi_manager_disconnect();
            vTaskDelay(pdMS_TO_TICKS(1500));
        } else {
            ESP_LOGW(TAG, "[net] интернет-сетей не видно");
        }
    }

data_part:
    /* ---- Сеть данных (шлюз машины) ----
     * ГЛАВНОЕ ПРАВИЛО: живое соединение НЕ рвать. Было так: connect_ex
     * возвращал таймаут на 9 мс раньше события «connected», цикл считал
     * попытку неудачной, начинал следующую — и обрывал УЖЕ РАБОЧУЮ сеть.
     * После этого HUD оставался без сети, и UDP-команды уходили в пустоту. */
    for (int attempt = 1; attempt <= START_MAX_ATTEMPTS; attempt++) {
        if (g_service_mode) { vTaskDelete(NULL); return; }
        /* Уже в сети машины — выходим, ничего не трогаем. */
        if (net_already_in(HUD_DATA_SSID)) {
            char ip[16];
            wifi_manager_get_ip(ip, sizeof(ip));
            ESP_LOGI(TAG, "[net] машина: уже подключены (ip=%s) — не трогаю", ip);
            break;
        }

        ESP_LOGI(TAG, "[net] машина: попытка %d/%d \"%s\"",
                 attempt, START_MAX_ATTEMPTS, HUD_DATA_SSID);

        if (scanned && !ap_list_has(recs, n, HUD_DATA_SSID)) {
            ESP_LOGW(TAG, "[net] \"%s\" не в эфире по результатам скана", HUD_DATA_SSID);
            vTaskDelay(pdMS_TO_TICKS(10000));
            scanned = wifi_manager_scan_all(recs, 32, &n);
            continue;
        }

        esp_err_t err = wifi_manager_connect_ex(HUD_DATA_SSID, HUD_DATA_PASS,
                                                15000, true);

        /* Даже при ошибке проверяем факт: соединение могло состояться
         * за миллисекунды до таймаута (гонка, видели в логе). */
        if (err != ESP_OK && net_already_in(HUD_DATA_SSID)) {
            ESP_LOGW(TAG, "[net] connect_ex дал %s, но сеть УЖЕ поднялась — считаю успехом",
                     esp_err_to_name(err));
            err = ESP_OK;
        }

        if (err == ESP_OK) {
            char ip[16];
            wifi_manager_get_ip(ip, sizeof(ip));
            ESP_LOGI(TAG, "[net] шлюз: ip=%s rssi=%d", ip, wifi_manager_get_rssi());
            break;
        }

        ESP_LOGW(TAG, "[net] не удалось: %s", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(10000));
    }

    /* Сеть машины поднята — сообщаем остальным. */
    if (net_already_in(HUD_DATA_SSID)) {
        g_car_net_ready = true;
        ESP_LOGI(TAG, "[net] сеть машины ГОТОВА — звук и заставка разблокированы");
    }

    ESP_LOGI(TAG, "[net] фоновый старт завершён");
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/*  Точка входа                                                              */
/* ------------------------------------------------------------------------- */


/* Стартовый звук: ждём подключения к сети машины (максимум 60 сек —
 * дальше играем всё равно, чтобы не молчать при отсутствии сети). */
static void boot_sound_task(void *arg)
{
    (void)arg;

    /* Ждём ФАКТ подключения к сети машины — БЕЗ таймаута (решение
     * 2026-12-12): без роутера системе работать нечему, поэтому звук —
     * признак «сеть есть, можно работать». Сеть поднимается иногда
     * мгновенно, иногда дольше — ждём сколько нужно.
     *
     * Проверяем и флаг, и реальный SSID: net_boot_task может крутиться
     * в повторах и не выставить флаг. */
    int64_t t0 = esp_timer_get_time();
    while (!g_car_net_ready && !net_already_in(HUD_DATA_SSID)) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    int64_t waited_ms = (esp_timer_get_time() - t0) / 1000;
    ESP_LOGI(TAG, "[boot] сеть машины есть (ждали %lld мс) — играю стартовый звук",
             (long long)waited_ms);

    sound_set_volume(SOUND_VOL_BOOT);
    sound_play(0, true);

    /* Через 3 секунды (BOOT отыграет) — вернуть рабочую громкость. */
    vTaskDelay(pdMS_TO_TICKS(3000));
    sound_set_volume(SOUND_VOL_NORMAL);

    vTaskDelete(NULL);
}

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
    ESP_LOGI(TAG, "[0/9] heap: int=%u psram=%u total_psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));

    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        ESP_LOGE(TAG, "[0/9] PSRAM НЕ ИНИЦИАЛИЗИРОВАН — это и есть причина");
    }

    /* ---- STAGE 1: NVS ---- */
    ESP_LOGI(TAG, "[1/9] NVS init...");
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "[1/9] NVS needs erase");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "[1/9] NVS ok");

    /* ---- STAGE 1b: лог на SD ----
     * Как можно раньше: если дальше что-то упадёт, запись уже работает.
     */
    ESP_LOGI(TAG, "[1b/9] логгер + SD...");
    if (logger_start() == ESP_OK) {
        ESP_LOGI(TAG, "[1b/9] логгер готов, файл: %s",
                 logger_file_path() ? logger_file_path() : "нет карты");
    }

    /* ---- Состояние и настройки отображения ----
     * Дефолты -> чтение ui_config.json с карты (если есть).
     * Если файла нет — создаём его с дефолтами, чтобы было что править.
     */
    hud_state_defaults(&g_state);
    esp_err_t cfg_err = ui_config_load(&g_state, true);
    ESP_LOGI(TAG, "[1b/9] настройки: %s",
             (cfg_err == ESP_OK) ? "из файла" :
             (cfg_err == ESP_ERR_NOT_FOUND) ? "дефолты (файл создан)" : "дефолты (ошибка файла)");

    /* ---- Якорь топлива (NVS) ---- */

    /* ---- STAGE 2: подсветка ДО дисплея ----
     * Намеренно рано: если после этого экран засветится белым/серым,
     * значит подсветка жива, а проблема в инициализации панели.
     * Если останется тёмным — проблема в подсветке или раньше.
     *
     * ВАЖНО: bsp_display_backlight_on() сама по себе не работает до
     * bsp_display_new() — LEDC-таймер настраивается внутри него.
     * Поэтому сначала bsp_display_brightness_init() явно.
     */
    ESP_LOGI(TAG, "[2/9] backlight early-on (диагностика)...");
    esp_err_t bl_init = bsp_display_brightness_init();
    ESP_LOGI(TAG, "[2/9] brightness_init: %s", esp_err_to_name(bl_init));
    esp_err_t bl = bsp_display_brightness_set(100);
    ESP_LOGI(TAG, "[2/9] brightness_set(100): %s", esp_err_to_name(bl));
    if (bl != ESP_OK) {
        ESP_LOGE(TAG, "[2/9] ПОДСВЕТКА НЕ ВКЛЮЧИЛАСЬ");
    }

    /* ---- STAGE 3: звук ---- */
    ESP_LOGI(TAG, "[3/9] звук: кодек + плеер...");
    if (sound_init() != ESP_OK) {
        ESP_LOGW(TAG, "[3/9] звук не поднялся (не критично)");
    } else {
        ESP_LOGI(TAG, "[3/9] звук готов");
    }
    drive_state_init();
    sound_events_init();
    location_init();
    weather_init();
    triplog_init();
    fatigue_init();
    fatigue_set_coords(location_lat(), location_lon());

    /* ---- STAGE 4: дисплей + LVGL ---- */
    ESP_LOGI(TAG, "[4/9] display start...");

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
        ESP_LOGE(TAG, "[4/9] display init FAILED — дальше идти некуда");
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            ESP_LOGE(TAG, "[4/9] display dead, spinning");
        }
    }
    g_disp = disp;

    ESP_LOGI(TAG, "[4/9] display ok: %dx%d, heap int=%u psram=%u",
             BSP_LCD_H_RES, BSP_LCD_V_RES,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    bsp_display_backlight_on();

    /* ---- Зеркало: стартуем в обычном режиме ----
     * Переключается одиночным кликом по зоне в центре экрана.
     * Зеркало у нас лево-право (mirror_y), поэтому передаём вторым флагом.
     */
    g_disp = disp;
    ESP_LOGI(TAG, "зеркало: старт в НОРМЕ (клик по центру — по кругу: "
                  "норма -> Y -> X -> норма)");
    apply_mirror();

    /* ---- Яркость и датчик освещённости ---- */
    if (backlight_init() != ESP_OK) {
        ESP_LOGW(TAG, "[4/9] автояркость не поднялась");
    }

    /* ---- STAGE 5: приборка ---- */
    ESP_LOGI(TAG, "[5/9] приборка...");
    if (bsp_display_lock(pdMS_TO_TICKS(5000))) {
        hud_view_init();
        light_screen_create();
        hud_view_set_status("запуск...", 0x00C8FF);
        hud_view_set_zone_cbs(on_zone_single, on_zone_double);
        hud_view_set_gps_click_cb(on_gps_click);
        hud_view_set_wifi_click_cb(on_wifi_click);
        gui_set_server_cb(on_server_click);
        stations_init();
        tires_init();
        trip_init();
        if (g_state.fuelPrice > 0.0f) {
            trip_set_fuel_price(g_state.fuelPrice);
        }
        refuel_panel_set_confirm_cb(on_refuel_confirm);
        refuel_panel_set_refueled_cb(on_refueled_click);
        refuel_panel_create();
        /* Нажатие на зону топлива открывает шторку. */
        gui_set_refuel_cb(refuel_panel_show);

        /* Навигация: свайпы между экранами и шторками.
         * Реестр экранов — в components/nav/nav.c (NAV_SCREENS). */
        if (ui_mainScreen != NULL) {
            nav_init(ui_mainScreen);
        }

        /* Заставка: две картинки по кругу (fade in/out), пока не
         * подключимся к сети машины. Нет файлов — не беда, идём дальше. */
        if (splash_show(SPLASH_IMG_A, SPLASH_IMG_B, splash_ready) == ESP_OK) {
            ESP_LOGI(TAG, "[5/9] заставка показана (до подключения к %s)",
                     HUD_DATA_SSID);
        }

        bsp_display_unlock();
        ESP_LOGI(TAG, "[5/9] приборка и шторка созданы");
    } else {
        ESP_LOGE(TAG, "[5/9] display lock TIMEOUT");
    }

    /* ---- STAGE 6: тач ----
     * BSP уже создал контроллер внутри bsp_display_start_with_config()
     * и зарегистрировал его как устройство ввода LVGL. Второй раз
     * bsp_touch_new() звать нельзя — это второй I2C-девайс на тот же адрес.
     */
    ESP_LOGI(TAG, "[6/9] touch check...");
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        if (indev != NULL) {
            set_row(s_lbl_touch, "GT911 ok", COL_OK);
            ESP_LOGI(TAG, "[6/9] touch ok (indev=%p)", indev);
        } else {
            set_row(s_lbl_touch, "no input dev", COL_WARN);
            ESP_LOGW(TAG, "[6/9] no input device");
        }
        bsp_display_unlock();
    }

    /* ---- STAGE 7: время (RTC -> при необходимости NTP) ---- */
    ESP_LOGI(TAG, "[7/9] время: RTC...");
    g_time_valid = clock_init_from_rtc();

    /* ---- STAGE 8: сеть ---- */
    ESP_LOGI(TAG, "[8/9] wifi init (esp_hosted через SDIO)...");
    ESP_LOGI(TAG, "[8/9] heap ДО wifi: int=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        set_row(s_lbl_wifi, "starting", COL_WARN);
        bsp_display_unlock();
    }

    esp_err_t werr = wifi_manager_init();
    if (werr != ESP_OK) {
        ESP_LOGE(TAG, "[8/9] wifi_manager_init FAILED: %s", esp_err_to_name(werr));
        if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
            set_row(s_lbl_wifi, "init failed", COL_ERR);
            bsp_display_unlock();
        }
    } else {
        ESP_LOGI(TAG, "[8/9] heap ПОСЛЕ wifi: int=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

        /* ---- Сокет поднимаем СРАЗУ ----
         * Он слушает INADDR_ANY:5000 и примет пакеты, как только сеть
         * появится. Экран при этом уже живой — ждать сеть не нужно.
         */
        ESP_LOGI(TAG, "[8/9] data_source: UDP :5000");
        esp_err_t derr = data_source_start(DATA_SOURCE_UDP);
        if (derr != ESP_OK) {
            ESP_LOGE(TAG, "[8/9] data_source_start failed: %s", esp_err_to_name(derr));
        }

        /* ---- Сеть и время — в ФОНЕ, не блокируя загрузку ----
         * Иначе полминуты ждём сеть на старте, а её может не быть.
         */
        xTaskCreate(net_boot_task, "net_boot", 6144, NULL, 3, NULL);

        /* ---- UDP-команды роутеру (0xBB) ----
         * Сокет отправки не требует сети — создаём заранее, чтобы первая
         * же заправка из шторки ушла без задержки. */
        udp_cmd_init();
        udp_cmd_set_net_check(udp_net_ready);

        /* ---- Автозаправка: чек с HP -> роутер ----
         * Версию последнего обработанного чека держим в NVS; пропущенный
         * номер догоним повторным GET. Опрос — раз в 10 минут. */
        refuel_version_load();
        refuel_flow_init();
        refuel_log_init();
    }

    /* ---- STAGE 8: финализация ---- */
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%dx%d JD9165", BSP_LCD_H_RES, BSP_LCD_V_RES);
        set_row(s_lbl_display, buf, COL_OK);
        /* Таймер приборки: обновление 4 Гц из снимка данных. */
        lv_timer_create(view_timer_cb, 100, NULL);
        bsp_display_unlock();
    }

    /* Заставку снимает её собственный таймер, когда подключимся к сети
     * машины (см. splash_ready). Здесь не трогаем — иначе снимем сразу. */

    ESP_LOGI(TAG, "[9/9] ### Fiona-HUD %s READY ###", HUD_VERSION);

    /* ---- BOOT-звук: играем, когда подключились к сети машины ----
     * Динамик на плате очень громкий, поэтому стартовый звук громче
     * (его надо услышать), а рабочие уведомления — тише.
     *
     * Звук ждёт сеть: раньше он играл сразу после READY, на фоне заставки
     * и ещё не поднятой сети — нестройно. Теперь ждём g_car_net_ready.
     */
    xTaskCreate(boot_sound_task, "boot_snd", 4096, NULL, 2, NULL);

    /* Дальше живём: этап 3 добавит приём потока шлюза. */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));

        /* Диагностика топлива: видно, что реально в состоянии. */
        ESP_LOGI(TAG, "fuel: router=%.1f (%s) | state validFuel=%d fuelValue=%.1f",
                 g_ext_fuel_l,
                 (g_ext_fuel_us != 0 &&
                  (esp_timer_get_time() - g_ext_fuel_us) < EXT_FUEL_TTL_MS * 1000LL)
                     ? "свежо" : "устарело",
                 (int)g_state.validFuel, g_state.fuelValue);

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
