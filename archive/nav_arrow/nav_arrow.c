/*
 * nav_arrow — реализация. См. nav_arrow.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nav_arrow.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"

static const char *TAG = "NAV";

/* ------------------------------------------------------------------------- */
/*  Геометрия                                                                */
/* ------------------------------------------------------------------------- */
/*
 * Все координаты — в локальной системе объекта 140x140.
 *
 *   cx, base_y   — центр и линия основания (ножка растёт вверх от неё)
 *   HALF_W       — половина толщины ножки
 *   HEAD_LEN     — длина наконечника
 *   HEAD_HALF    — половина ширины наконечника
 *
 * Кончик наконечника P(θ) едет по дуге:
 *   P_x = cx + SPAN_X * sin(θ)
 *   P_y = PY_MID - AMP_Y * cos(θ)
 *
 * При θ=0   : P=(70, 58)  — высоко по центру, острие на 28
 * При θ=90  : P=(105, 80) — вправо, острие на 135
 * При θ=180 : P=(70, 102) — острие на 132 = уровень основания
 *
 * То есть при развороте острие ложится на линию основания, как у знака.
 */
#define CX        70.0f
#define BASE_Y   132.0f
#define HALF_W     8.0f    /* толщина ножки 16 */
#define HEAD_LEN  30.0f
#define HEAD_HALF 20.0f    /* ширина наконечника 40 */
#define SPAN_X    35.0f
#define PY_MID    80.0f
#define AMP_Y     22.0f
#define HANDLE_K   0.42f   /* длина ручки Безье как доля расстояния */

static lv_obj_t *s_obj        = NULL;
static float     s_angle      = 0.0f;
static bool      s_visible    = false;
static bool      s_mirrored   = false;
static bool      s_boot_anim  = false;
static lv_timer_t *s_boot_timer = NULL;
static float     s_boot_phase = 0.0f;

/* ------------------------------------------------------------------------- */
/*  Отрисовка                                                                */
/* ------------------------------------------------------------------------- */

typedef struct { float x, y; } pt_t;

static pt_t tip_point(float th)
{
    pt_t p = {
        CX + SPAN_X * sinf(th),
        PY_MID - AMP_Y * cosf(th),
    };
    return p;
}

/* Единичный вектор направления (куда смотрит наконечник). */
static pt_t dir_vec(float th)
{
    pt_t d = { sinf(th), -cosf(th) };
    return d;
}

/* Единичный вектор нормали (вправо от направления). */
static pt_t norm_vec(float th)
{
    pt_t n = { cosf(th), sinf(th) };
    return n;
}

static void vec_path_build(lv_vector_path_t *path, float th, float ox, float oy)
{
    const pt_t P = tip_point(th);
    const pt_t d = dir_vec(th);
    const pt_t n = norm_vec(th);

    /* Точки кромок у наконечника. */
    pt_t p_left  = { P.x - HALF_W * n.x, P.y - HALF_W * n.y };
    pt_t p_right = { P.x + HALF_W * n.x, P.y + HALF_W * n.y };

    /* Крылья наконечника и острие. */
    pt_t wing_l  = { P.x - HEAD_HALF * n.x, P.y - HEAD_HALF * n.y };
    pt_t wing_r  = { P.x + HEAD_HALF * n.x, P.y + HEAD_HALF * n.y };
    pt_t tip     = { P.x + HEAD_LEN * d.x, P.y + HEAD_LEN * d.y };

    /* Длина ручки Безье — от расстояния основания до кромки. */
    float dx0 = p_left.x - (CX - HALF_W);
    float dy0 = p_left.y - BASE_Y;
    float dist = sqrtf(dx0 * dx0 + dy0 * dy0);
    float k = dist * HANDLE_K;

    /* Левая кромка ножки: внизу вертикально, вверху по касательной. */
    pt_t c1_l = { CX - HALF_W, BASE_Y - k };
    pt_t c2_l = { p_left.x - k * d.x, p_left.y - k * d.y };

    float dx1 = p_right.x - (CX + HALF_W);
    float dy1 = p_right.y - BASE_Y;
    float dist2 = sqrtf(dx1 * dx1 + dy1 * dy1);
    float k2 = dist2 * HANDLE_K;

    pt_t c1_r = { CX + HALF_W, BASE_Y - k2 };
    pt_t c2_r = { p_right.x - k2 * d.x, p_right.y - k2 * d.y };

    /* --- Контур --- */
    lv_fpoint_t p;

    p.x = CX - HALF_W + ox; p.y = BASE_Y + oy;
    lv_vector_path_move_to(path, &p);

    p.x = c1_l.x + ox; p.y = c1_l.y + oy;
    lv_fpoint_t p2 = { c2_l.x + ox, c2_l.y + oy };
    lv_fpoint_t p3 = { p_left.x + ox, p_left.y + oy };
    lv_vector_path_cubic_to(path, &p, &p2, &p3);

    p.x = wing_l.x + ox; p.y = wing_l.y + oy;
    lv_vector_path_line_to(path, &p);

    p.x = tip.x + ox; p.y = tip.y + oy;
    lv_vector_path_line_to(path, &p);

    p.x = wing_r.x + ox; p.y = wing_r.y + oy;
    lv_vector_path_line_to(path, &p);

    p.x = p_right.x + ox; p.y = p_right.y + oy;
    lv_vector_path_line_to(path, &p);

    p.x = c2_r.x + ox; p.y = c2_r.y + oy;
    p2.x = c1_r.x + ox; p2.y = c1_r.y + oy;
    p3.x = CX + HALF_W + ox; p3.y = BASE_Y + oy;
    lv_vector_path_cubic_to(path, &p, &p2, &p3);

    lv_vector_path_close(path);
}

static void draw_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL) {
        return;
    }

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    float th = s_angle * (float)M_PI / 180.0f;
    if (s_mirrored) {
        /* Отражение в стекле: угол инвертируется, иначе навигация
         * покажет противоположное направление. */
        th = -th;
    }

    lv_vector_dsc_t *dsc = lv_vector_dsc_create(layer);
    lv_vector_dsc_set_fill_color(dsc, lv_color_hex(0x00E5FF));
    lv_vector_dsc_set_fill_opa(dsc, LV_OPA_COVER);

    lv_vector_path_t *path = lv_vector_path_create(LV_VECTOR_PATH_QUALITY_MEDIUM);
    vec_path_build(path, th, (float)coords.x1, (float)coords.y1);

    lv_vector_dsc_add_path(dsc, path);
    lv_draw_vector(dsc);

    lv_vector_path_delete(path);
    lv_vector_dsc_delete(dsc);
}

/* ------------------------------------------------------------------------- */
/*  Заставка                                                                 */
/* ------------------------------------------------------------------------- */

static void boot_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_boot_anim) {
        return;
    }

    /* Качание −90 → 0 → +90 → 0, период ~4 сек (20 Гц, шаг 50 мс). */
    s_boot_phase += 0.025f;
    if (s_boot_phase > 1.0f) {
        s_boot_phase -= 1.0f;
    }

    float a = sinf(s_boot_phase * 2.0f * (float)M_PI) * 90.0f;
    nav_arrow_set_angle(a);
}

void nav_arrow_boot_anim_start(void)
{
    if (s_boot_timer != NULL) {
        return;
    }
    s_boot_anim = true;
    s_boot_phase = 0.0f;
    s_boot_timer = lv_timer_create(boot_timer_cb, 50, NULL);  /* 20 Гц */
    ESP_LOGI(TAG, "заставка запущена");
}

void nav_arrow_boot_anim_stop(void)
{
    if (s_boot_timer) {
        lv_timer_delete(s_boot_timer);
        s_boot_timer = NULL;
    }
    s_boot_anim = false;
    ESP_LOGI(TAG, "заставка остановлена");
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t nav_arrow_init(int x, int y)
{
    if (s_obj != NULL) {
        return ESP_OK;
    }

    s_obj = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_size(s_obj, NAV_ARROW_SIZE, NAV_ARROW_SIZE);
    lv_obj_set_pos(s_obj, x, y);
    lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_obj, draw_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);

    ESP_LOGI(TAG, "стрелка создана в (%d,%d), размер %d", x, y, NAV_ARROW_SIZE);
    return ESP_OK;
}

void nav_arrow_set_angle(float angle)
{
    /* Нормализация в -180..180 */
    while (angle > 180.0f)  angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;

    if (fabsf(angle - s_angle) < 0.01f) {
        return;
    }
    s_angle = angle;

    if (s_obj) {
        lv_obj_invalidate(s_obj);
    }
}

float nav_arrow_get_angle(void)
{
    return s_angle;
}

void nav_arrow_show(bool show)
{
    if (s_obj == NULL) {
        return;
    }
    if (show) {
        lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_obj);
    } else {
        lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    }
    s_visible = show;
}

bool nav_arrow_is_visible(void)
{
    return s_visible;
}

void nav_arrow_set_mirrored(bool mirrored)
{
    if (s_mirrored != mirrored) {
        s_mirrored = mirrored;
        if (s_obj) {
            lv_obj_invalidate(s_obj);
        }
        ESP_LOGI(TAG, "зеркальный режим: %d", (int)mirrored);
    }
}
