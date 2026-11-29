/*
 * hud_view — адаптер: телеметрия → сеттеры приборки.
 *
 * Единственное место, где данные встречаются с отрисовкой. Приборка
 * (ui_mainScreen.c) не знает, откуда пришли числа, а источник данных
 * не знает, как они выглядят. Здесь они соединяются.
 *
 * Правило: сеттер вызывается ТОЛЬКО если данные валидны. Где данных нет —
 * на экране остаётся то, что нарисовано по умолчанию, а не выдуманный ноль.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hud_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Создать экран приборки (один раз). Вызывать под блокировкой LVGL. */
void hud_view_init(void);

/** Обновить экран по снимку телеметрии. Вызывать под блокировкой LVGL. */
void hud_view_update(const hud_telemetry_t *tel);

/** Служебное состояние: связь, источник, время. */
void hud_view_set_status(const char *text, uint32_t color);

/** Достоверность времени: false -> на экране прочерк --:--:--. */
void hud_view_set_time_valid(bool valid);

#ifdef __cplusplus
}
#endif
