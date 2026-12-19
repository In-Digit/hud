/*
 * ui_common — общие примитивы интерфейса (кнопки, поля).
 *
 * ЗАЧЕМ: раньше каждая кнопка создавалась через lv_obj_create +
 * remove_style_all и собственные стили, а нажатия никто не рисовал
 * (нет LV_STATE_PRESSED) — не понять, нажалось ли. Здесь один общий
 * способ делать кнопку с ВИДИМЫМ откликом на касание.
 *
 * Отклик: при нажатии фон темнеет и кнопка слегка «усаживается»
 * (transform_scale 0.95). Это стандартно и читается однозначно.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Применить стиль нажатия к любому кликабельному объекту.
 * Вызывать сразу после создания и установки базовых стилей.
 */
void ui_common_apply_pressed(lv_obj_t *obj);

/** Для картинок-иконок: при нажатии затемняем (opa) — bg нет. */
void ui_common_apply_pressed_image(lv_obj_t *obj);

/**
 * Создать кнопку с текстом и откликом на нажатие.
 * Аналог существующих make_key/mk_button, но с pressed-реакцией.
 */
lv_obj_t *ui_common_button(lv_obj_t *parent, const char *text,
                           int x, int y, int w, int h,
                           uint32_t bg, uint32_t fg,
                           lv_event_cb_t cb, void *user);

#ifdef __cplusplus
}
#endif
