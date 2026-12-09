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
#include "fuel_anchor.h"
#include "esp_http_client.h"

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

typedef enum { FIELD_LITERS = 0, FIELD_ODO = 1, FIELD_PRICE = 2, FIELD_HUD_SPEED = 3, FIELD_GPS_SPEED = 4 } field_t;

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

static bool         s_visible   = false;
static refuel_mode_t s_mode     = REFUEL_MODE_ADD;
static field_t      s_active    = FIELD_LITERS;

static uint32_t s_liters   = 0;    /* целые литры */
static uint32_t s_odo_mi   = 0;    /* целые мили */
static uint32_t s_price    = 0;    /* цена в КОПЕЙКАХ за литр (0 = не введена) */
static uint32_t s_hud_kmh  = 0;    /* скорость по HUD (масштаб резины) */
static uint32_t s_gps_kmh  = 0;    /* скорость по GPS */
static lv_obj_t *s_box_hud = NULL;
static lv_obj_t *s_box_gps = NULL;
static lv_obj_t *s_lbl_hud = NULL;
static lv_obj_t *s_lbl_gps = NULL;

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

    /* Поля скоростей (масштаб резины) — всегда видимы. */
    if (s_lbl_hud) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_hud_kmh);
        lv_label_set_text(s_lbl_hud, buf);
    }
    if (s_lbl_gps) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_gps_kmh);
        lv_label_set_text(s_lbl_gps, buf);
    }
    if (s_box_hud) {
        lv_obj_set_style_bg_color(s_box_hud,
            lv_color_hex(s_active == FIELD_HUD_SPEED ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_hud,
            lv_color_hex(s_active == FIELD_HUD_SPEED ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
    }
    if (s_box_gps) {
        lv_obj_set_style_bg_color(s_box_gps,
            lv_color_hex(s_active == FIELD_GPS_SPEED ? COLOR_ACTIVE : COLOR_FIELD), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_box_gps,
            lv_color_hex(s_active == FIELD_GPS_SPEED ? COLOR_ACCENT : 0x203040), LV_PART_MAIN);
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
    case FIELD_HUD_SPEED:
        s_hud_kmh = s_hud_kmh * 10 + (uint32_t)d;
        if (s_hud_kmh > 300) s_hud_kmh = 300;
        break;
    case FIELD_GPS_SPEED:
        s_gps_kmh = s_gps_kmh * 10 + (uint32_t)d;
        if (s_gps_kmh > 300) s_gps_kmh = 300;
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
    case FIELD_HUD_SPEED: s_hud_kmh /= 10; break;
    case FIELD_GPS_SPEED: s_gps_kmh /= 10; break;
    }
    refresh();
}

static void input_clear(void)
{
    switch (s_active) {
    case FIELD_LITERS:    s_liters  = 0; break;
    case FIELD_ODO:       s_odo_mi  = 0; break;
    case FIELD_PRICE:     s_price   = 0; break;
    case FIELD_HUD_SPEED: s_hud_kmh = 0; break;
    case FIELD_GPS_SPEED: s_gps_kmh = 0; break;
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

static void on_select_liters(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_LITERS;
    refresh();
}

static void on_select_odo(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_ODO;
    refresh();
}

static void on_select_price(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_PRICE;
    refresh();
}

static void on_select_hud_speed(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_HUD_SPEED;
    refresh();
}

static void on_select_gps_speed(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_active = FIELD_GPS_SPEED;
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

    char body[128];
    snprintf(body, sizeof(body),
             "{\"liters\":%.1f,\"full\":%s,\"odo_miles\":%lu,\"price\":%.2f}",
             (float)s_liters,
             full ? "true" : "false",
             (unsigned long)s_odo_mi,
             price);

    /* Факт уходит РОУТЕРУ. Без роутера заправку НЕ считаем вообще:
     * роутер — единственный владелец бака. Не доставил — нет заправки. */
    esp_err_t err = http_post_json("/api/refuel", body);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "заправка отправлена роутеру: %s", body);
    } else {
        ESP_LOGW(TAG, "роутер не принял заправку (%s) — не учтена", esp_err_to_name(err));
    }

    /* Масштаб резины: если введены ОБЕ скорости — шлём роутеру,
     * он сделает k = gps/hud (простая замена, без усреднения). */
    if (s_hud_kmh > 0 && s_gps_kmh > 0) {
        char speed_body[64];
        snprintf(speed_body, sizeof(speed_body),
                 "{\"hud\":%lu,\"gps\":%lu}",
                 (unsigned long)s_hud_kmh, (unsigned long)s_gps_kmh);
        esp_err_t serr = http_post_json("/api/tank/calib", speed_body);
        ESP_LOGI(TAG, "калибровка резины: %s (%s)",
                 speed_body, serr == ESP_OK ? "роутер принял" : "не доставлено");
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
    s_box_price  = make_field(s_panel, 30, 226, 420, 60, "ЦЕНА (₽/л)",
                              on_select_price, &s_lbl_price);

    /* Поля скоростей для калибровки резины (необязательны).
     * Ввёл обе — при ГОТОВО уйдёт на роутер как k = gps/hud. */
    s_box_hud = make_field(s_panel, 30, 294, 420, 54, "СКОРОСТЬ ПО HUD",
                           on_select_hud_speed, &s_lbl_hud);
    s_box_gps = make_field(s_panel, 30, 356, 420, 54, "СКОРОСТЬ ПО GPS",
                           on_select_gps_speed, &s_lbl_gps);

    /* ---- Кнопки режима: будничная заправка / калибровка / инициализация ----
     * Вместо старой галочки «полный бак» — две явные кнопки режима. */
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

void refuel_panel_show(void)
{
    if (s_panel == NULL) {
        return;
    }

    /* Начальные значения из якоря, если он есть. */
    float cur = 0.0f;
    s_liters = fuel_anchor_get_liters(&cur) ? (uint32_t)(cur + 0.5f) : 0;

    uint32_t odo = 0;
    s_odo_mi = fuel_anchor_get_odo(&odo) ? (uint32_t)((float)odo / MILES_TO_KM + 0.5f) : 0;

    s_mode = REFUEL_MODE_ADD;   /* по умолчанию — обычная заправка */
    s_price = 0;
    s_active = FIELD_LITERS;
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

void refuel_panel_hide(void)
{
    if (s_panel == NULL || !s_visible) {
        return;
    }
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    s_visible = false;
    ESP_LOGI(TAG, "шторка скрыта");
}

bool refuel_panel_is_visible(void)
{
    return s_visible;
}

bool refuel_panel_handle_touch(void)
{
    return s_visible;
}
