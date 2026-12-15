/*
 * refuel_panel — шторка заправки (выезжает снизу).
 *
 * Три режима (кнопки внизу шторки):
 *
 *   ОБЫЧНАЯ ЗАПРАВКА (активна по умолчанию):
 *     ввожу СКОЛЬКО ЗАЛИЛ + цену. Роутер: full=false (просто добавить).
 *
 *   КАЛИБРОВКА:
 *     ввожу СКОЛЬКО ЗАЛИЛ + одометр. Роутер: full=true (полный бак — якорь,
 *     невязка правит базу счётчика). Признак «полный бак» освобождён.
 *
 *   ИНИЦИАЛИЗАЦИЯ:
 *     ввожу СКОЛЬКО СЕЙЧАС В БАКЕ + одометр. Роутер: полный бак — первая
 *     точка истины (это не заправка, а установка стартового состояния).
 *
 * Цена (₽/л) — необязательна, не рисуем (задел на будущее, поле в состоянии
 * остаётся) — НО передаётся роутеру в /api/refuel (price), чтобы поездки
 * могли учесть стоимость.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Режим ввода. */
typedef enum {
    REFUEL_MODE_ADD = 0,      /* обычная заправка: +литры */
    REFUEL_MODE_CALIB,        /* калибровка полного бака */
    REFUEL_MODE_INIT,         /* инициализация: сколько сейчас в баке */
} refuel_mode_t;

/** Создать шторку (один раз, под блокировкой LVGL). */
esp_err_t refuel_panel_create(void);

/** Показать (выезд снизу). */
void refuel_panel_show(void);

/** Выбранная в шторке АЗС (алиас) или "" — для журнала заправок. */
const char *refuel_panel_station(void);

/** Скрыть. */
void refuel_panel_hide(void);

/** Поднять панель поверх остальных объектов верхнего слоя. */
void refuel_panel_raise(void);

/** Видима ли сейчас. */
bool refuel_panel_is_visible(void);

/**
 * Колбэк после подтверждения заправки.
 * price — введённая цена за литр (₽), 0 если не вводили.
 */
typedef void (*refuel_confirm_cb_t)(refuel_mode_t mode, float liters,
                                    float odo_miles, float price);
void refuel_panel_set_confirm_cb(refuel_confirm_cb_t cb);

/**
 * Кнопка «ЗАПРАВИЛСЯ»: человек говорит, что заправился, но литров пока
 * не знает. main пытается забрать чек; не вышло — занимает из канистры.
 */
void refuel_panel_set_refueled_cb(void (*cb)(void));

/**
 * Обработка нажатий. Вызывать из основного цикла при появлении касания.
 * Возвращает true, если касание обработано шторкой (значит, его не надо
 * отдавать приборке).
 */
bool refuel_panel_handle_touch(void);

#ifdef __cplusplus
}
#endif
