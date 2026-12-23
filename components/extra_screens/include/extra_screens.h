/*
 * extra_screens — дополнительные экраны и шторки-заглушки.
 *
 * Пока это пустые экраны с названием по центру: нужны, чтобы проверить
 * механику листания и жестов. Наполним позже.
 *
 * ПРОКРУТКИ НЕТ: всё содержимое должно помещаться целиком.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Экран настроек: громкость, резина, ожидание чека, инициализация. */
lv_obj_t *settings_screen_create(void);

/** Обновить экран настроек (статус ожидания мог измениться). */
void settings_screen_refresh(void);

/** Экран логов / диагностики (14 живых строк). */
lv_obj_t *logs_screen_create(void);

/** Обновить экран логов. Вызывать раз в секунду из LVGL-таймера. */
void logs_screen_update(void);

/** Экран «детали поездки» (горизонтальный свайп). */
lv_obj_t *trip_screen_create(void);
/** Обновить экран поездки (раз в секунду, пока виден). */
void trip_screen_update(void);

/** Шторка мультимедиа (свайп вниз). */
lv_obj_t *create_media_curtain(void);
/** Показать шторку мультимедиа с анимацией. */
void media_curtain_show(void);
/** Скрыть шторку мультимедиа (кнопка ЗАКРЫТЬ). */
void media_curtain_hide(void);

#ifdef __cplusplus
}
#endif
