/*
 * refuel_panel — шторка заправки с цифровой клавиатурой.
 *
 * Компоновка (1024x400, выезжает снизу):
 *
 *   +-------------------------------------------------------------+
 *   | ЗАПРАВКА                                                    |
 *   | режим: сколько залил / сколько в баке                       |
 *   |                                                             |
 *   | [ ЛИТРЫ:  30        ]          7   8   9                    |
 *   | [ ОДОМЕТР: 197177   ]          4   5   6                    |
 *   |                                1   2   3                    |
 *   | [ ПОЛНЫЙ БАК ]                 C   0   <-                   |
 *   |                                                             |
 *   | [ ГОТОВО ]  [ ОТМЕТА ]                                      |
 *   +-------------------------------------------------------------+
 *
 * Поле выбирается касанием (подсвечивается). Цифры вводятся с клавиатуры:
 * набрать 197177 — шесть нажатий, а не тысяча нажатий «+10».
 *
 * Два режима, переключаются «ПОЛНЫЙ БАК»:
 *   выкл — вводится СКОЛЬКО ЗАЛИЛ, одометр скрыт;
 *   вкл  — вводится СКОЛЬКО СЕЙЧАС В БАКЕ и одометр в милях.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "refuel_panel.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"

#include "gui_assets.h"
#include "ui_common.h"
#include "esp_http_client.h"
#include "udp_cmd.h"
#include "stations.h"
#include "refuel_flow.h"

static const char *TAG = "REFUEL";

#define PANEL_W       1024
#define PANEL_H       600
#define PANEL_Y_HIDE  700
#define PANEL_Y_SHOW  (600 - PANEL_H)

#define COLOR_BG      0x0A0F14
#define COLOR_ACCENT  0x00C8FF
#define COLOR_TEXT    0x9AA7B4
#define COLOR_FIELD   0x14202A
#define COLOR_ACTIVE  0x0A3A4A
#define COLOR_KEY     0x1E2A33
#define COLOR_OK      0x004400
#define COLOR_CANCEL  0x440000

typedef enum { FIELD_LITERS = 0, FIELD_ODO = 1, FIELD_PRICE = 2 } field_t;

static lv_obj_t *s_panel      = NULL;
static lv_obj_t *s_lbl_mode   = NULL;
static lv_obj_t *s_box_liters = NULL;
static lv_obj_t *s_box_odo    = NULL;
static lv_obj_t *s_box_price  = NULL;
static lv_obj_t *s_lbl_liters = NULL;
static lv_obj_t *s_lbl_odo    = NULL;
static lv_obj_t *s_lbl_price  = NULL;
static lv_obj_t *s_btn_calib  = NULL;
static lv_obj_t *s_lbl_calib  = NULL;
static lv_obj_t *s_btn_init   = NULL;
static lv_obj_t *s_lbl_init   = NULL;
static lv_obj_t *s_btn_refueled = NULL;
static lv_obj_t *s_lbl_refueled = NULL;
static void (*s_cb_refueled)(void) = NULL;

static bool         s_visible   = false;
static refuel_mode_t s_mode     = REFUEL_MODE_ADD;
static field_t      s_active    = FIELD_LITERS;

static uint32_t s_liters   = 0;    /* целые литры */
static uint32_t s_odo_mi   = 0;    /* целые мили */
static uint32_t s_price    = 0;    /* цена в КОПЕЙКАХ за литр (0 = не введена) */
static int       s_station_idx = 0;  /* выбранная АЗС (индекс в списке) */
static lv_obj_t *s_dd_station  = NULL; /* выпадающий список АЗС */
static char      s_station_opts[STATIONS_MAX * (STATIONS_ALIAS_LEN + 1) + 8];

/* ------------------------------------------------------------------------- */
/*  Отрисовка                                                                */
/* ------------------------------------------------------------------------- */

static void refresh(void)
{
    char buf[48];

    if (s_lbl_liters) {
        snprintf(buf, sizeof(buf), "%lu л", (unsigned long)s_liters);
        lv_label_set_text(s_lbl_liters, buf);
    }
    if (s_lbl_odo) {
        snprintf(buf, sizeof(buf), "%lu миль", (unsigned long)s_odo_mi);
        lv_label_set_text(s_lbl_odo, buf);
    }
    if (s_lbl_price) {
        snprintf(buf, sizeof(buf), "%lu.%02lu", (unsigned long)(s_price / 100),
                 (unsigned long)(s_price % 100));
        lv_label_set_text(s_lbl_price, buf);
    }

    /* Подсветка активного поля */
    lv_color_t lit_c   = lv_color_hex(COLOR_ACTIVE);
    lv_color_t lit_bor = lv_color_hex(COLOR_ACCENT);
    lv_color_t idle_c  = lv_color_hex(COLOR_FIELD);
    lv_color_t idle_bo = lv_color_hex(0x203040);
    if (s_box_liters) {
        lv_obj_set_style_bg_color(s_box_liters,
            lv_color_hex(s_active == FIELD_LITERS ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_liters,
            lv_color_hex(s_active == FIELD_LITERS ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }
    if (s_box_odo) {
        lv_obj_set_style_bg_color(s_box_odo,
            lv_color_hex(s_active == FIELD_ODO ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_odo,
            lv_color_hex(s_active == FIELD_ODO ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }
    if (s_box_price) {
        lv_obj_set_style_bg_color(s_box_price,
            lv_color_hex(s_active == FIELD_PRICE ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_price,
            lv_color_hex(s_active == FIELD_PRICE ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }
    (void)lit_c; (void)lit_bor; (void)idle_c; (void)idle_bo;

    /* Режим */
    if (s_lbl_mode) {
        const char *mode_txt =
            s_mode == REFUEL_MODE_CALIB ? "режим: КАЛИБРОВКА (полный бак)"
          : s_mode == REFUEL_MODE_INIT  ? "режим: ИНИЦИАЛИЗАЦИЯ (сколько в баке)"
          :                               "режим: заправка (сколько залил)";
        lv_label_set_text(s_lbl_mode, mode_txt);
        lv_obj_set_style_text_color(s_lbl_mode,
            lv_color_hex(s_mode == REFUEL_MODE_ADD ? COLOR_ACCENT : 0x00FF66), LV_PART_MAIN);
    }

    /* Кнопка «ЗАПРАВИЛСЯ»: блокируется, пока ждём чек. */
    if (s_btn_refueled && s_lbl_refueled) {
        bool pending = refuel_flow_is_pending();
        lv_label_set_text(s_lbl_refueled, pending ? "ЖДУ ЧЕК" : "ЗАПРАВИЛСЯ");
        lv_obj_set_style_text_color(s_lbl_refueled,
            lv_color_hex(pending ? 0x888888 : 0x00FF66), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_btn_refueled,
            lv_color_hex(pending ? 0x222222 : 0x003366), LV_PART_MAIN);
        if (pending) {
            lv_obj_remove_flag(s_btn_refueled, LV_OBJ_FLAG_CLICKABLE);
        } else {
            lv_obj_add_flag(s_btn_refueled, LV_OBJ_FLAG_CLICKABLE);
        }
    }

    if (s_btn_calib) {
        lv_obj_set_style_bg_color(s_btn_calib,
            lv_color_hex(s_mode == REFUEL_MODE_CALIB ? 0x006600 : COLOR_KEY), LV_PART_MAIN);
    }
    if (s_lbl_calib) {
        lv_obj_set_style_text_color(s_lbl_calib,
            lv_color_hex(s_mode == REFUEL_MODE_CALIB ? 0x00FF66 : COLOR_TEXT), LV_PART_MAIN);
    }
    if (s_btn_init) {
        lv_obj_set_style_bg_color(s_btn_init,
            lv_color_hex(s_mode == REFUEL_MODE_INIT ? 0x006600 : COLOR_KEY), LV_PART_MAIN);
    }
    if (s_lbl_init) {
        lv_obj_set_style_text_color(s_lbl_init,
            lv_color_hex(s_mode == REFUEL_MODE_INIT ? 0x00FF66 : COLOR_TEXT), LV_PART_MAIN);
    }

    /* Одометр нужен в КАЛИБРОВКА и ИНИЦИАЛИЗАЦИЯ; цена — всегда. */
    bool need_odo = (s_mode != REFUEL_MODE_ADD);
    if (s_box_odo) {
        if (need_odo) {
            lv_obj_remove_flag(s_box_odo, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_box_odo, LV_OBJ_FLAG_HIDDEN);
            if (s_active == FIELD_ODO) {
                s_active = FIELD_LITERS;
            }
        }
    }

}

/* ------------------------------------------------------------------------- */
/*  Ввод                                                                     */
/* ------------------------------------------------------------------------- */

static void input_digit(int d)
{
    switch (s_active) {
    case FIELD_LITERS:
        s_liters = s_liters * 10 + (uint32_t)d;
        if (s_liters > 99) s_liters = 99;
        break;
    case FIELD_ODO:
        s_odo_mi = s_odo_mi * 10 + (uint32_t)d;
        if (s_odo_mi > 999999) s_odo_mi = 999999;
        break;
    case FIELD_PRICE:
        /* Цена в КОПЕЙКАХ: 6370 = 63.70 ₽. Ввод «6370» = четыре нажатия. */
        s_price = s_price * 10 + (uint32_t)d;
        if (s_price > 9999) s_price = 9999;   /* 99.99 ₽ — предел */
        break;
    }
    refresh();
}

static void input_backspace(void)
{
    switch (s_active) {
    case FIELD_LITERS:    s_liters  /= 10; break;
    case FIELD_ODO:       s_odo_mi  /= 10; break;
    case FIELD_PRICE:     s_price   /= 10; break;
    }
    refresh();
}

static void input_clear(void)
{
    switch (s_active) {
    case FIELD_LITERS:    s_liters  = 0; break;
    case FIELD_ODO:       s_odo_mi  = 0; break;
    case FIELD_PRICE:     s_price   = 0; break;
    }
    refresh();
}

/* ------------------------------------------------------------------------- */
/*  Обработчики                                                              */
/* ------------------------------------------------------------------------- */

static void on_digit(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    input_digit(d);
}

static void on_backspace(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    input_backspace();
}

static void on_clear(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    input_clear();
}

/* Выбор АЗС в списке — запоминаем (в NVS, алиасом). */
static void on_station_changed(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) {
        return;
    }
    if (s_dd_station == NULL) {
        return;
    }
    uint32_t sel = lv_dropdown_get_selected(s_dd_station);
    s_station_idx = (int)sel;
    stations_set_selected(s_station_idx);
    ESP_LOGI(TAG, "выбрана АЗС: %s", stations_get(s_station_idx));
}

static void on_select_liters(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_LITERS;
    ESP_LOGI(TAG, "выбрано поле: ЛИТРЫ");
    refresh();
}

static void on_select_odo(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_ODO;
    ESP_LOGI(TAG, "выбрано поле: ОДОМЕТР");
    refresh();
}

static void on_select_price(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_PRICE;
    ESP_LOGI(TAG, "выбрано поле: ЦЕНА");
    refresh();
}

/* Режим: калибровка полного бака. */
static void on_calib(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_mode = REFUEL_MODE_CALIB;
    refresh();
}

/* Режим: инициализация (сколько сейчас в баке). */
static void on_init(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_mode = REFUEL_MODE_INIT;
    refresh();
}

/* Обычная заправка (активна по умолчанию). */
static void on_add(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_mode = REFUEL_MODE_ADD;
    refresh();
}

void refuel_panel_set_refueled_cb(void (*cb)(void))
{
    s_cb_refueled = cb;
}

/* «ЗАПРАВИЛСЯ»: человек подтвердил факт, литры пока неизвестны.
 * main попробует забрать чек; не выйдет — займёт из канистры. */
static void on_refueled(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if (s_cb_refueled) {
        s_cb_refueled();
    }
    refresh();
}

static refuel_confirm_cb_t s_confirm_cb = NULL;

void refuel_panel_set_confirm_cb(refuel_confirm_cb_t cb)
{
    s_confirm_cb = cb;
}

/* Адрес роутера: шлюз Fiona-net, HTTP порт 80. */
#define ROUTER_HTTP_URL  "http://192.168.4.1"

/* Отправка заправки роутеру. Возвращает ESP_OK при 200. */
static esp_err_t http_post_json(const char* path, const char* body)
{
    char url[128];
    snprintf(url, sizeof(url), "%s%s", ROUTER_HTTP_URL, path);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 4000,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (cli == NULL) {
        return ESP_FAIL;
    }
    esp_http_client_set_post_field(cli, body, strlen(body));
    esp_http_client_set_header(cli, "Content-Type", "application/json");
    esp_err_t err = esp_http_client_perform(cli);
    int status = esp_http_client_get_status_code(cli);
    esp_http_client_cleanup(cli);

    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "HTTP %s -> %d (%s)", path, status, esp_err_to_name(err));
        return err != ESP_OK ? err : ESP_FAIL;
    }
    return ESP_OK;
}

static void on_ok(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

    /* Факт заправки уходит РОУТЕРУ — он владелец бака и калибровок.
     * HUD больше сам не считает: только сообщает факт и читает готовое.
     * Режимы: ADD -> +литры (full=false); CALIB/INIT -> полный бак (full=true). */
    bool full = (s_mode != REFUEL_MODE_ADD);
    float price = s_price > 0 ? (float)s_price / 100.0f : 0.0f;

    /* Ручной ввод — через refuel_flow: он закрывает ожидание чека
     * (если было) и восполняет виртуальную канистру.
     * Режимы: ADD — дозаправка; CALIB — полный бак; INIT — точное значение. */
    bool is_init = (s_mode == REFUEL_MODE_INIT);
    esp_err_t err = refuel_flow_on_manual((float)s_liters, full, is_init,
                                          (uint32_t)s_odo_mi);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "ручной ввод отправлен: %.1f л, full=%d init=%d, цена %.2f",
                 (float)s_liters, (int)full, (int)is_init, price);
    } else {
        ESP_LOGW(TAG, "ручной ввод не ушёл (%s)", esp_err_to_name(err));
    }

    if (s_confirm_cb) {
        s_confirm_cb(s_mode, (float)s_liters, (float)s_odo_mi, price);
    }

    refuel_panel_hide();
}

static void on_cancel(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    refuel_panel_hide();
}

/* ------------------------------------------------------------------------- */
/*  Помощники рисования                                                      */
/* ------------------------------------------------------------------------- */

static lv_obj_t *make_key(lv_obj_t *parent, const char *text, int x, int y,
                          int w, int h, uint32_t bg, uint32_t fg,
                          lv_event_cb_t cb, void *user)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);

    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    }
    ui_common_apply_pressed(btn);
    return btn;
}

static lv_obj_t *make_field(lv_obj_t *parent, int x, int y, int w, int h,
                            const char *caption, lv_event_cb_t cb,
                            lv_obj_t **out_label)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, w, h);
    lv_obj_set_pos(box, x, y);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(box, lv_color_hex(COLOR_FIELD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_hex(0x203040), LV_PART_MAIN);
    lv_obj_set_style_radius(box, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, NULL);
    ui_common_apply_pressed(box);

    lv_obj_t *cap = lv_label_create(box);
    lv_label_set_text(cap, caption);
    lv_obj_set_pos(cap, 14, 8);
    lv_obj_set_style_text_font(cap, &ui_font_BaseFont16, LV_PART_MAIN);
    lv_obj_set_style_text_color(cap, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);

    lv_obj_t *val = lv_label_create(box);
    lv_label_set_text(val, "0");
    lv_obj_set_pos(val, 14, 32);
    lv_obj_set_style_text_font(val, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(val, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);

    if (out_label) {
        *out_label = val;
    }
    return box;
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t refuel_panel_create(void)
{
    if (s_panel != NULL) {
        return ESP_OK;
    }

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_panel, PANEL_W, PANEL_H);
    lv_obj_set_pos(s_panel, 0, PANEL_Y_HIDE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(COLOR_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_panel, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_panel, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);

    /* ---- Заголовок ---- */
    lv_obj_t *title = lv_label_create(s_panel);
    lv_label_set_text(title, "ЗАПРАВКА");
    lv_obj_set_pos(title, 30, 10);
    lv_obj_set_style_text_font(title, &ui_font_BaseFont, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);

    s_lbl_mode = lv_label_create(s_panel);
    lv_obj_set_pos(s_lbl_mode, 30, 44);
    lv_obj_set_style_text_font(s_lbl_mode, &ui_font_BaseFont16, LV_PART_MAIN);

    /* ---- Поля ввода (левая колонка) ---- */
    s_box_liters = make_field(s_panel, 30, 90, 420, 60, "ЛИТРЫ (залил)",
                              on_select_liters, &s_lbl_liters);
    s_box_odo    = make_field(s_panel, 30, 158, 420, 60, "ОДОМЕТР (МИЛИ)",
                              on_select_odo, &s_lbl_odo);
    s_box_price  = make_field(s_panel, 30, 226, 420, 60, "ЦЕНА (руб/л)",
                              on_select_price, &s_lbl_price);

    /* Выпадающий список АЗС: алиасы из чеков («АЗС 10029 — Петергоф, ...»).
     * Пополняется по мере появления новых чеков. */
    {
        int n = stations_count();
        s_station_opts[0] = 0;
        size_t pos = 0;
        for (int i = 0; i < n && i < STATIONS_MAX; i++) {
            int w = snprintf(s_station_opts + pos, sizeof(s_station_opts) - pos,
                             "%s%s", (i == 0) ? "" : "\n", stations_get(i));
            if (w <= 0) break;
            pos += (size_t)w;
            if (pos >= sizeof(s_station_opts) - 1) break;
        }

        s_dd_station = lv_dropdown_create(s_panel);
        lv_dropdown_set_options(s_dd_station, s_station_opts);
        lv_dropdown_set_selected(s_dd_station, 0);
        lv_obj_set_pos(s_dd_station, 30, 294);
        lv_obj_set_size(s_dd_station, 420, 54);
        lv_obj_set_style_text_font(s_dd_station, &ui_font_BaseFont16, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_dd_station, lv_color_hex(COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_text_color(s_dd_station, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);

        /* ВАЖНО: всплывающий СПИСОК — отдельный объект, он НЕ наследует
         * шрифт кнопки. Без этого русские названия АЗС рисуются
         * квадратиками (шрифт списка — montserrat, без кириллицы). */
        /* Стрелка dropdown — символ LV_SYMBOL_DOWN (U+F107), которого в
         * шрифте проекта НЕТ (рисуется квадратиком). Ставим ASCII-символ,
         * который точно есть. */
        lv_dropdown_set_symbol(s_dd_station, "v");

        /* Выбор запоминается в NVS (алиасом) и поднимается при следующем
         * открытии шторки. */
        s_station_idx = stations_get_selected();
        lv_dropdown_set_selected(s_dd_station, (uint32_t)s_station_idx);
        lv_obj_add_event_cb(s_dd_station, on_station_changed,
                            LV_EVENT_VALUE_CHANGED, NULL);

        lv_obj_t *dd_list = lv_dropdown_get_list(s_dd_station);
        if (dd_list != NULL) {
            lv_obj_set_style_text_font(dd_list, &ui_font_BaseFont16, LV_PART_MAIN);
            lv_obj_set_style_text_font(dd_list, &ui_font_BaseFont16, LV_PART_SELECTED);
            lv_obj_set_style_bg_color(dd_list, lv_color_hex(COLOR_BG), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(dd_list, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_text_color(dd_list, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
            lv_obj_set_style_text_color(dd_list, lv_color_hex(0x00FF66), LV_PART_SELECTED);
            lv_obj_set_style_bg_color(dd_list, lv_color_hex(COLOR_ACTIVE), LV_PART_SELECTED);
        }

        s_station_idx = 0;
    }

    /* ---- Кнопки режима: будничная заправка / калибровка / инициализация ----
     * Вместо старой галочки «полный бак» — две явные кнопки режима. */
    /* «ЗАПРАВИЛСЯ»: забрать чек и применить. Пока чек не пришёл —
     * кнопка неактивна с надписью «жду чек». */
    s_btn_refueled = make_key(s_panel, "", 30, 356, 420, 52, 0x003366, 0x000000,
                              on_refueled, NULL);
    s_lbl_refueled = lv_label_create(s_btn_refueled);
    lv_label_set_text(s_lbl_refueled, "ЗАПРАВИЛСЯ");
    lv_obj_center(s_lbl_refueled);
    lv_obj_set_style_text_font(s_lbl_refueled, &ui_font_BaseFont16, LV_PART_MAIN);

    s_btn_calib = make_key(s_panel, "", 30, 416, 205, 52, COLOR_KEY, 0x000000,
                           on_calib, NULL);
    s_lbl_calib = lv_label_create(s_btn_calib);
    lv_label_set_text(s_lbl_calib, "КАЛИБРОВКА");
    lv_obj_center(s_lbl_calib);
    lv_obj_set_style_text_font(s_lbl_calib, &ui_font_BaseFont16, LV_PART_MAIN);

    s_btn_init = make_key(s_panel, "", 245, 416, 205, 52, COLOR_KEY, 0x000000,
                          on_init, NULL);
    s_lbl_init = lv_label_create(s_btn_init);
    lv_label_set_text(s_lbl_init, "ИНИЦИАЛИЗАЦИЯ");
    lv_obj_center(s_lbl_init);
    lv_obj_set_style_text_font(s_lbl_init, &ui_font_BaseFont16, LV_PART_MAIN);

    /* ---- Готово / отмена ---- */
    make_key(s_panel, "ГОТОВО", 30, 528, 200, 56, COLOR_OK, 0x00FF66, on_ok, NULL);
    make_key(s_panel, "ОТМЕНА", 250, 528, 200, 56, COLOR_CANCEL, 0xFF5555, on_cancel, NULL);

    /* ---- Цифровая клавиатура (правая колонка) ---- */
    /* 3 колонки x 4 строки */
    const int kx0 = 520, ky0 = 90, kw = 138, kh = 74, gap = 16;
    struct { const char *t; int d; lv_event_cb_t cb; } keys[12] = {
        { "1", 1, on_digit }, { "2", 2, on_digit }, { "3", 3, on_digit },
        { "4", 4, on_digit }, { "5", 5, on_digit }, { "6", 6, on_digit },
        { "7", 7, on_digit }, { "8", 8, on_digit }, { "9", 9, on_digit },
        { "C", 0, on_clear }, { "0", 0, on_digit }, { "<", 0, on_backspace },
    };

    for (int i = 0; i < 12; i++) {
        int col = i % 3;
        int row = i / 3;
        int x = kx0 + col * (kw + gap);
        int y = ky0 + row * (kh + gap);

        uint32_t bg = COLOR_KEY;
        uint32_t fg = COLOR_ACCENT;
        if (keys[i].cb == on_clear)       { bg = 0x442200; fg = 0xFFAA00; }
        else if (keys[i].cb == on_backspace) { bg = 0x442200; fg = 0xFFAA00; }

        make_key(s_panel, keys[i].t, x, y, kw, kh, bg, fg,
                 keys[i].cb, (void *)(intptr_t)keys[i].d);
    }

    refresh();
    ESP_LOGI(TAG, "шторка создана (клавиатура)");
    return ESP_OK;
}

/* Выбранная в шторке АЗС (алиас). Пустая строка — не выбрана. */
const char *refuel_panel_station(void)
{
    static char out[STATIONS_ALIAS_LEN];
    int n = stations_count();
    int idx = s_station_idx;
    if (idx < 0 || idx >= n) {
        out[0] = 0;
        return out;
    }
    snprintf(out, sizeof(out), "%s", stations_get(idx));
    return out;
}

void refuel_panel_show(void)
{
    if (s_panel == NULL) {
        return;
    }

    /* Поля ввода начинаем с нуля: в режиме «заправка» вводится СКОЛЬКО
     * ЗАЛИЛ, а не текущий остаток. Остаток знает роутер — он и покажет. */
    s_liters = 0;
    s_odo_mi = 0;

    s_mode = REFUEL_MODE_ADD;   /* по умолчанию — обычная заправка */
    s_price = 0;
    s_active = FIELD_LITERS;

    /* Список АЗС мог пополниться новым чеком — перечитываем при открытии. */
    if (s_dd_station != NULL) {
        int n = stations_count();
        s_station_opts[0] = 0;
        size_t pos = 0;
        for (int i = 0; i < n && i < STATIONS_MAX; i++) {
            int w = snprintf(s_station_opts + pos, sizeof(s_station_opts) - pos,
                             "%s%s", (i == 0) ? "" : "\n", stations_get(i));
            if (w <= 0) break;
            pos += (size_t)w;
            if (pos >= sizeof(s_station_opts) - 1) break;
        }
        lv_dropdown_set_options(s_dd_station, s_station_opts);
        if (s_station_idx >= n) s_station_idx = 0;
        s_station_idx = stations_get_selected();
        lv_dropdown_set_selected(s_dd_station, (uint32_t)s_station_idx);
    }

    refresh();

    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(s_panel, PANEL_Y_HIDE);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_values(&a, PANEL_Y_HIDE, PANEL_Y_SHOW);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    s_visible = true;
    ESP_LOGI(TAG, "шторка показана");
}

/* Колбэк завершения анимации закрытия: прячем панель. */
static void hide_anim_done_cb(lv_anim_t *a)
{
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj != NULL) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Поднять панель на передний план верхнего слоя: поверх холста жестов,
 * иначе холст перехватит клики по кнопкам. */
void refuel_panel_raise(void)
{
    if (s_panel != NULL && s_visible) {
        lv_obj_move_foreground(s_panel);
    }
}

void refuel_panel_hide(void)
{
    if (s_panel == NULL || !s_visible) {
        return;
    }

    /* Уезжает вниз, как и приезжала — мгновенное исчезновение режет глаз. */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_values(&a, lv_obj_get_y(s_panel), PANEL_Y_HIDE);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_set_ready_cb(&a, hide_anim_done_cb);
    lv_anim_start(&a);

    s_visible = false;
    ESP_LOGI(TAG, "шторка уезжает");
}

bool refuel_panel_is_visible(void)
{
    return s_visible;
}

bool refuel_panel_handle_touch(void)
{
    return s_visible;
}
