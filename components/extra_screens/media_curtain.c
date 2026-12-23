/*
 * media_curtain — шторка мультимедиа (свайп вниз).
 *
 * ЗАЧЕМ: раньше вниз открывалась шторка поездки. Мультимедиа —
 * частый экран (громкость, трек), поездка — редкий. Поэтому поездка
 * стала отдельным экраном (горизонтальный свайп), а вниз — мультимедиа.
 *
 * РЕСИВЕР ОДНОСТОРОННИЙ: состояние не читается, показываем не его,
 * а то, что шлём. Индикация состояния/громкости НЕ нужна (согласовано).
 *
 * РАСКЛАДКА:
 *   - транспорт: назад / плей-пауза / вперёд (крупно)
 *   - 6 колонок x 2 ряда: ВКЛ/ВЫКЛ, Общая, Surround, Center, Sub, Mute
 *     (верх — «+», низ — «−»; ВКЛ/ВЫКЛ и MUTE — одна кнопка в колонке)
 *   - режим 2.0/5.1 — кнопка-цикл (справа от колонок)
 *   - строка режимов плейлиста (4)
 *   - строка источников (7)
 *
 * КОДЫ ИК пока не пришли — кнопки вызывают заглушки media_send();
 * когда придут коды, будет TABLE «действие -> протокол+код» на карте.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extra_screens.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "gui_assets.h"
#include "ui_common.h"

static const char *TAG = "MEDIACURT";

#define C_BG      0x0A0F14
#define C_ACCENT  0x00C8FF
#define C_TEXT    0x9AA7B4
#define C_VALUE   0x00FF66
#define C_DIM     0x556677
#define C_KEY     0x1E2A33
#define C_KEY_FG  0x00C8FF

/* Действия (логические имена — коды придут позже). */
typedef enum {
    ACT_POWER = 0,
    ACT_MUTE,
    ACT_VOL_UP, ACT_VOL_DOWN,
    ACT_SURR_UP, ACT_SURR_DOWN,
    ACT_CEN_UP, ACT_CEN_DOWN,
    ACT_SUB_UP, ACT_SUB_DOWN,
    ACT_TRACK_PREV, ACT_TRACK_NEXT, ACT_PLAY_PAUSE,
    ACT_MODE_NEXT,
    ACT_SRC_HDMI, ACT_SRC_ARC, ACT_SRC_COX, ACT_SRC_OPT,
    ACT_SRC_PCUSB, ACT_SRC_BT, ACT_SRC_USB,
    ACT_PLAYLIST_LINEAR, ACT_PLAYLIST_RANDOM,
    ACT_PLAYLIST_REPEAT_ONE, ACT_PLAYLIST_REPEAT_ALL,
} media_action_t;

static lv_obj_t *s_curtain = NULL;

/* ------------------------------------------------------------------------- */

/* Заглушка: когда появятся ИК-коды, здесь будет отправка. */
static void media_send(media_action_t action)
{
    ESP_LOGI(TAG, "медиа-действие %d (ИК-коды ещё не заданы)", (int)action);
}

static void on_close(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    media_curtain_hide();
}

static void on_action(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    media_action_t act = (media_action_t)(intptr_t)lv_event_get_user_data(e);
    media_send(act);
}

static lv_obj_t *mk_text(lv_obj_t *parent, const char *text, int x, int y,
                         const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

/* Кнопка-действие (с pressed-откликом). Возвращает кнопку. */
static lv_obj_t *mk_act(lv_obj_t *parent, const char *text,
                        int x, int y, int w, int h,
                        uint32_t bg, uint32_t fg,
                        media_action_t act)
{
    return ui_common_button(parent, text, x, y, w, h, bg, fg,
                            on_action, (void *)(intptr_t)act);
}

/* ------------------------------------------------------------------------- */
/*  Создание                                                                 */
/* ------------------------------------------------------------------------- */

lv_obj_t *create_media_curtain(void)
{
    lv_display_t *disp = lv_display_get_default();
    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (w <= 0) w = 1024;
    if (h <= 0) h = 600;

    s_curtain = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_curtain);
    lv_obj_remove_flag(s_curtain, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(s_curtain, 0, LV_PART_MAIN);
    lv_obj_set_size(s_curtain, w, h);
    lv_obj_set_pos(s_curtain, 0, 0);
    lv_obj_set_style_bg_color(s_curtain, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_curtain, LV_OPA_COVER, LV_PART_MAIN);

    /* ---- Заголовок ---- */
    mk_text(s_curtain, "МУЛЬТИМЕДИА", 30, 14, &ui_font_BaseFont20, C_ACCENT);

    /* Кнопка ЗАКРЫТЬ — правый верхний угол. */
    ui_common_button(s_curtain, "ЗАКРЫТЬ", 820, 8, 174, 44,
                     0x442222, 0xFF8888, on_close, NULL);

    /* ---- Транспорт (крупно) ---- */
    const int ty = 70;
    const int th = 90;
    mk_act(s_curtain, "<<", 30, ty, 200, th, C_KEY, C_KEY_FG, ACT_TRACK_PREV);
    mk_act(s_curtain, "|> PLAY", 250, ty, 240, th, C_KEY, C_KEY_FG, ACT_PLAY_PAUSE);
    mk_act(s_curtain, ">>", 510, ty, 200, th, C_KEY, C_KEY_FG, ACT_TRACK_NEXT);

    /* ---- Шесть колонок: + сверху, − снизу ---- */
    const int cy = 190;
    const int ch = 70;
    const int colw = 150;
    const int gap = 10;
    const int c0 = 30;

    /* 0: ВКЛ/ВЫКЛ (одна кнопка на две строки) */
    mk_act(s_curtain, "ВКЛ/ВЫКЛ", c0, cy, colw, ch*2 + gap,
           C_KEY, C_KEY_FG, ACT_POWER);

    /* 1..4: громкость, surround, center, sub (плюс сверху, минус снизу) */
    struct { const char *name; media_action_t up, down; } pairs[] = {
        { "ОБЩ",  ACT_VOL_UP,  ACT_VOL_DOWN  },
        { "SURR", ACT_SURR_UP, ACT_SURR_DOWN },
        { "CEN",  ACT_CEN_UP,  ACT_CEN_DOWN  },
        { "SUB",  ACT_SUB_UP,  ACT_SUB_DOWN  },
    };
    for (int i = 0; i < 4; i++) {
        int x = c0 + (i + 1) * (colw + gap);
        mk_act(s_curtain, "+", x, cy, colw, ch, C_KEY, C_KEY_FG, pairs[i].up);
        mk_act(s_curtain, "-", x, cy + ch + gap, colw, ch, C_KEY, C_KEY_FG, pairs[i].down);
        /* подпись по центру между кнопками */
        lv_obj_t *lbl = mk_text(s_curtain, pairs[i].name, x, cy + ch + 22,
                                &ui_font_BaseFont16, C_DIM);
        lv_obj_set_width(lbl, colw);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }

    /* 5: MUTE */
    mk_act(s_curtain, "MUTE", c0 + 5 * (colw + gap), cy, colw, ch*2 + gap,
           C_KEY, C_KEY_FG, ACT_MUTE);

    /* ---- Режим 2.0/5.1 — кнопка-цикл (справа от колонок) ---- */
    mk_act(s_curtain, "2.0/5.1", 30, 340, 300, 60, C_KEY, C_KEY_FG, ACT_MODE_NEXT);

    /* ---- Режимы плейлиста (строка) ---- */
    const int py = 420;
    const int pw = 225;
    const int ph = 56;
    mk_act(s_curtain, "ЛИНЕЙНО",  30,  py, pw, ph, C_KEY, C_KEY_FG, ACT_PLAYLIST_LINEAR);
    mk_act(s_curtain, "СЛУЧАЙНО", 265, py, pw, ph, C_KEY, C_KEY_FG, ACT_PLAYLIST_RANDOM);
    mk_act(s_curtain, "ПОВТОР 1", 500, py, pw, ph, C_KEY, C_KEY_FG, ACT_PLAYLIST_REPEAT_ONE);
    mk_act(s_curtain, "ПОВТОР ВСЕ", 735, py, pw, ph, C_KEY, C_KEY_FG, ACT_PLAYLIST_REPEAT_ALL);

    /* ---- Источники (строка) ---- */
    const int sy = 490;
    const int sw = 130;
    const int sh = 56;
    struct { const char *name; media_action_t act; } srcs[] = {
        { "HDMI",   ACT_SRC_HDMI  },
        { "ARC",    ACT_SRC_ARC   },
        { "COX",    ACT_SRC_COX   },
        { "OPT",    ACT_SRC_OPT   },
        { "PC-USB", ACT_SRC_PCUSB },
        { "BT",     ACT_SRC_BT    },
        { "USB",    ACT_SRC_USB   },
    };
    for (int i = 0; i < 7; i++) {
        mk_act(s_curtain, srcs[i].name, 30 + i * (sw + 6), sy, sw, sh,
               C_KEY, C_KEY_FG, srcs[i].act);
    }

    lv_obj_add_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "шторка мультимедиа создана");
    return s_curtain;
}

/* Скрыть с анимацией: уезжает вниз. Зовётся кнопкой ЗАКРЫТЬ. */
void media_curtain_hide(void)
{
    if (s_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_curtain);
    lv_anim_set_values(&a, lv_obj_get_y(s_curtain), h);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    lv_obj_add_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "шторка мультимедиа уезжает");
}

/* Показать с анимацией: выезжает снизу (свайп вниз). */
void media_curtain_show(void)
{
    if (s_curtain == NULL) {
        return;
    }

    lv_display_t *disp = lv_display_get_default();
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (h <= 0) h = 600;

    lv_obj_set_pos(s_curtain, 0, h);
    lv_obj_remove_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_curtain);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_curtain);
    lv_anim_set_values(&a, h, 0);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_time(&a, 250);
    lv_anim_start(&a);

    ESP_LOGI(TAG, "шторка мультимедиа приезжает снизу");
}
