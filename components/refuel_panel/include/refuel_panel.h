/*
 * refuel_panel — шторка заправки (выезжает снизу).
 *
 * Два режима, переключаются галочкой «полный бак»:
 *
 *   ОБЫЧНАЯ ЗАПРАВКА (галочка выключена):
 *     ввожу СКОЛЬКО ЗАЛИЛ, одометр не вводится.
 *     Якорь: топливо += введённое, одометр не меняется.
 *
 *   ИНИЦИАЛИЗАЦИЯ / КОРРЕКТИРОВКА (галочка включена):
 *     ввожу СКОЛЬКО СЕЙЧАС В БАКЕ и одометр в МИЛЯХ.
 *     Якорь перезаписывается целиком.
 *
 * Цена, стоимость заправки — не рисуем (задел на будущее, поля в структуре
 * состояния остаются).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Создать шторку (один раз, под блокировкой LVGL). */
esp_err_t refuel_panel_create(void);

/** Показать (выезд снизу). */
void refuel_panel_show(void);

/** Скрыть. */
void refuel_panel_hide(void);

/** Видима ли сейчас. */
bool refuel_panel_is_visible(void);

/**
 * Колбэк после подтверждения заправки.
 * full=false — «+литров к якорю», full=true — «полный бак: литры + одометр».
 */
typedef void (*refuel_confirm_cb_t)(bool full, float liters, float odo_miles);
void refuel_panel_set_confirm_cb(refuel_confirm_cb_t cb);

/**
 * Обработка нажатий. Вызывать из основного цикла при появлении касания.
 * Возвращает true, если касание обработано шторкой (значит, его не надо
 * отдавать приборке).
 */
bool refuel_panel_handle_touch(void);

#ifdef __cplusplus
}
#endif
