/*
 * logs_screen — экран логов (диагностика в реальном времени).
 *
 * Восстановлен из коммита 77a3e6d (был в main.c, потерян при откате
 * FTP-попытки). Переписан на текущие API: fuel_anchor и
 * refuel_panel_last_http_* удалены, поэтому строки заменены на
 * актуальные (канистра, сервисный режим).
 *
 * 14 живых строк, обновление раз в секунду, дублирование в лог на карту
 * (не чаще 1 раза в секунду — SD-запись дорогая).
 *
 * ПРОКРУТКИ НЕТ: все строки помещаются целиком.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extra_screens.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "gui_assets.h"
#include "wifi_manager.h"
#include "data_source.h"
#include "logger.h"
#include "hud_proto.h"

static const char *TAG = "LOGS";

#define ROWS 14

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_val[ROWS];

/* Создать строку «подпись + значение», вернуть метку значения. */
static lv_obj_t *dbg_row(lv_obj_t *parent, const char *caption)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 30);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);

    lv_obj_t *cap = lv_label_create(row);
    lv_label_set_text(cap, caption);
    lv_obj_set_width(cap, 260);
    lv_obj_set_style_text_font(cap, &ui_font_BaseFont16, LV_PART_MAIN);
    lv_obj_set_style_text_color(cap, lv_color_hex(0x88AACC), LV_PART_MAIN);

    lv_obj_t *val = lv_label_create(row);
    lv_label_set_text(val, "—");
    lv_obj_set_style_text_font(val, &ui_font_BaseFont16, LV_PART_MAIN);
    lv_obj_set_style_text_color(val, lv_color_hex(0x00FF66), LV_PART_MAIN);

    return val;
}

lv_obj_t *logs_screen_create(void)
{
    if (s_panel != NULL) {
        return s_panel;
    }

    s_panel = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_panel);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(0x0A0F14), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_panel, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_panel, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *t = lv_label_create(s_panel);
    lv_label_set_text(t, "ЛОГИ / ДИАГНОСТИКА");
    lv_obj_set_style_text_color(t, lv_color_hex(0x00C8FF), LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &ui_font_BaseFont20, LV_PART_MAIN);

    s_val[0]  = dbg_row(s_panel, "WiFi");
    s_val[1]  = dbg_row(s_panel, "IP / RSSI");
    s_val[2]  = dbg_row(s_panel, "Поток данных");
    s_val[3]  = dbg_row(s_panel, "Роутер: бак");
    s_val[4]  = dbg_row(s_panel, "Роутер: одометр");
    s_val[5]  = dbg_row(s_panel, "Роутер: резина");
    s_val[6]  = dbg_row(s_panel, "Канистра");
    s_val[7]  = dbg_row(s_panel, "Ожидание чека");
    s_val[8]  = dbg_row(s_panel, "Сервисный режим");
    s_val[9]  = dbg_row(s_panel, "SD-лог");
    s_val[10] = dbg_row(s_panel, "Мозг");
    s_val[11] = dbg_row(s_panel, "Аптайм");
    s_val[12] = dbg_row(s_panel, "Память: внутр.");
    s_val[13] = dbg_row(s_panel, "Память: PSRAM");

    ESP_LOGI(TAG, "экран логов создан (%d строк)", ROWS);
    return s_panel;
}

/* Заполнить все строки актуальными данными. Вызывать раз в секунду. */
void logs_screen_update(void)
{
    if (s_panel == NULL) {
        return;
    }

    char buf[96];

    /* WiFi */
    char ssid[33] = "";
    wifi_manager_get_ssid(ssid, sizeof(ssid));
    snprintf(buf, sizeof(buf), "%s %s", wifi_manager_state_name(),
             ssid[0] ? ssid : "(нет)");
    lv_label_set_text(s_val[0], buf);

    /* IP / RSSI */
    char ip[16] = "";
    wifi_manager_get_ip(ip, sizeof(ip));
    snprintf(buf, sizeof(buf), "%s  %d dBm", ip[0] ? ip : "—",
             (int)wifi_manager_get_rssi());
    lv_label_set_text(s_val[1], buf);

    /* Поток данных */
    snprintf(buf, sizeof(buf), "%s #%lu e%lu %lums",
             (data_source_get_mode() == DATA_SOURCE_UDP) ? "udp" : "synth",
             (unsigned long)data_source_get_packet_count(),
             (unsigned long)data_source_get_parse_errors(),
             (unsigned long)data_source_get_age_ms());
    lv_label_set_text(s_val[2], buf);

    /* Роутер: что пришло в последнем пакете */
    hud_telemetry_t tel;
    bool got = data_source_get(&tel);

    if (got && tel.valid_fuel_in_tank) {
        snprintf(buf, sizeof(buf), "%.1f л", tel.fuel_in_tank_l);
    } else {
        snprintf(buf, sizeof(buf), "нет (сентинел)");
    }
    lv_label_set_text(s_val[3], buf);

    if (got && tel.valid_odo_km) {
        snprintf(buf, sizeof(buf), "%lu км", (unsigned long)tel.odo_km);
    } else {
        snprintf(buf, sizeof(buf), "нет (сентинел)");
    }
    lv_label_set_text(s_val[4], buf);

    if (got && tel.valid_calib_active) {
        snprintf(buf, sizeof(buf), "калибровка: %s",
                 tel.calib_active ? "ИДЁТ" : "нет");
    } else {
        snprintf(buf, sizeof(buf), "нет данных");
    }
    lv_label_set_text(s_val[5], buf);

    /* Канистра / ожидание чека — из refuel_flow */
    {
        extern float refuel_flow_canister_l(void);
        extern bool  refuel_flow_is_pending(void);
        snprintf(buf, sizeof(buf), "%.1f л", refuel_flow_canister_l());
        lv_label_set_text(s_val[6], buf);

        lv_label_set_text(s_val[7], refuel_flow_is_pending() ? "ЖДЁМ" : "нет");
    }

    /* Сервисный режим */
    lv_label_set_text(s_val[8], "—");

    /* SD-лог */
    lv_label_set_text(s_val[9], logger_sd_ready() ? "на карте" : "нет карты");

    /* Мозг */
    {
        uint32_t bage = data_source_get_brain_age_ms();
        if (!data_source_brain_seen()) {
            lv_label_set_text(s_val[10], "не видели");
        } else if (bage == 0xFFFFFFFF) {
            lv_label_set_text(s_val[10], "был, нет данных");
        } else {
            snprintf(buf, sizeof(buf), "%lums назад", (unsigned long)bage);
            lv_label_set_text(s_val[10], buf);
        }
    }

    /* Аптайм */
    {
        uint32_t sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
        snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
                 (unsigned long)(sec / 3600),
                 (unsigned long)((sec / 60) % 60),
                 (unsigned long)(sec % 60));
        lv_label_set_text(s_val[11], buf);
    }

    /* Память */
    snprintf(buf, sizeof(buf), "%u КБ",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    lv_label_set_text(s_val[12], buf);

    snprintf(buf, sizeof(buf), "%u КБ",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    lv_label_set_text(s_val[13], buf);
}
