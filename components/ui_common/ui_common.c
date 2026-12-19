/*
 * ui_common — общие примитивы интерфейса. См. ui_common.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ui_common.h"
#include "gui_assets.h"

#include <stdio.h>

void ui_common_apply_pressed_image(lv_obj_t *obj)
{
    if (!obj) return;
    lv_style_t *ps = lv_malloc(sizeof(lv_style_t));
    lv_style_init(ps);
    lv_style_set_opa(ps, LV_OPA_50);
    lv_style_set_transform_scale(ps, 950);
    lv_obj_add_style(obj, ps, LV_PART_MAIN | LV_STATE_PRESSED);
}

void ui_common_apply_pressed(lv_obj_t *obj)
{
    if (!obj) return;

    /* Тёмный фон + лёгкое «усаживание» при нажатии. */
    lv_style_t *ps = lv_malloc(sizeof(lv_style_t));
    lv_style_init(ps);
    lv_style_set_bg_color(ps, lv_color_hex(0x000000));
    lv_style_set_bg_opa(ps, LV_OPA_30);
    lv_style_set_transform_scale(ps, 950);      /* 0.95 */
    lv_style_set_transform_pivot_x(ps, lv_obj_get_width(obj) / 2);
    lv_style_set_transform_pivot_y(ps, lv_obj_get_height(obj) / 2);
    lv_obj_add_style(obj, ps, LV_PART_MAIN | LV_STATE_PRESSED);
}

lv_obj_t *ui_common_button(lv_obj_t *parent, const char *text,
                           int x, int y, int w, int h,
                           uint32_t bg, uint32_t fg,
                           lv_event_cb_t cb, void *user)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_set_style_text_font(lbl, &ui_font_BaseFont20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg), LV_PART_MAIN);

    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    }

    ui_common_apply_pressed(btn);
    return btn;
}
