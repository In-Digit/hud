/*
 * gui_assets — объявления картинок и шрифтов приборки.
 *
 * В оригинальном проекте они лежали в сгенерированном SquareLine-файле ui.h
 * вместе с десятками ненужных экранов. Здесь только то, что реально
 * использует ui_mainScreen: 9 картинок и 4 шрифта.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "lvgl.h"

/* Инфополя: 9 строк каждое, каждому выводимому значению — своя строка. */
#define FIONA_INFO_LINES    9
#define FIONA_INFO_LINE_H   21

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Обратные вызовы наружу ----
 * Приборка не знает про шторку заправки и прочие модули: она только
 * сообщает «нажали». Кто обработает — решает main.
 */
typedef void (*gui_void_cb_t)(void);

/** Нажали на зону топлива (открыть шторку заправки). */
void gui_set_refuel_cb(gui_void_cb_t cb);

/** Клик по иконке сервера (правый нижний угол) — сервисный режим FTP. */
void gui_set_server_cb(gui_void_cb_t cb);

/* ---- Картинки (LVGL 9, нативный формат с альфой) ---- */
LV_IMG_DECLARE(ui_img_speed_png);
LV_IMG_DECLARE(ui_img_iconwifi_png);
LV_IMG_DECLARE(ui_img_serverwifi_png);
LV_IMG_DECLARE(ui_img_gps_png);
LV_IMG_DECLARE(ui_img_esp_png);
LV_IMG_DECLARE(ui_img_green_cat_png);
LV_IMG_DECLARE(ui_img_yellow_cat_png);
LV_IMG_DECLARE(ui_img_cyan_cat_png);
LV_IMG_DECLARE(ui_img_red_cat_png);

/* ---- Шрифты ---- */
LV_FONT_DECLARE(ui_font_BaseFont);
LV_FONT_DECLARE(ui_font_BaseFont16);
LV_FONT_DECLARE(ui_font_BaseFont20);
LV_FONT_DECLARE(ui_font_Digital);
LV_FONT_DECLARE(ui_font_SSaverFont);

#ifdef __cplusplus
}
#endif
