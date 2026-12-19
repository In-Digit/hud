// ui_mainScreen.c
// ПОЛНАЯ РЕАЛИЗАЦИЯ ЖИВОГО ДАШБОРДА "Soul of Fiona"
// LVGL 9.x, ESP32-P4, дисплей 1024x600
// Версия 4.0: Финальная версия с полным API управления цветом, изображениями,
// клик-зонами, текстовыми метками и синхронизацией с CarData.
// Все массивы и функции приведены полностью, без сокращений.

#include "ui_mainScreen.h"
#include "gui_assets.h"
#include "ui_common.h"
#include <math.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

/* Пороги и цвета топлива (из config.py мозга; переопределяются ui_config.json).
 * Здесь — дефолты: жёлтый с 15 л, красный с 7 л. */
#ifndef FUEL_YELLOW_THRESHOLD
#define FUEL_YELLOW_THRESHOLD   15.0f
#endif
#ifndef FUEL_RED_THRESHOLD
#define FUEL_RED_THRESHOLD      7.0f
#endif
#ifndef COLOR_RED
#define COLOR_RED               0xFF3333
#endif
#ifndef COLOR_YELLOW
#define COLOR_YELLOW            0xFFFF00
#endif
#ifndef COLOR_GREEN
#define COLOR_GREEN             0x00FF00
#endif

lv_obj_t * ui_mainScreen = NULL;
lv_obj_t * ui_LabelFuel = NULL;
lv_obj_t * ui_LabelSpeedDigit = NULL;
lv_obj_t * ui_LabelTaho = NULL;
lv_obj_t * ui_LabelTime = NULL;
lv_obj_t * ui_LabelRashod = NULL;
lv_obj_t * ui_LabelTempNum = NULL;
lv_obj_t * ui_LabelVentPWM = NULL;
lv_obj_t * ui_LabelDashStatusDown = NULL;
lv_obj_t * ui_LabelOdo = NULL;
lv_obj_t * ui_LabelDeyOdo = NULL;
lv_obj_t * ui_LabelInfoLeft = NULL;
lv_obj_t * ui_LabelInfoRight = NULL;

/* Многострочные инфополя: 9 строк каждое, каждому значению своя. */
lv_obj_t * ui_InfoLeft[FIONA_INFO_LINES];
lv_obj_t * ui_InfoRight[FIONA_INFO_LINES];

lv_obj_t * ui_ImageSpeed = NULL;
lv_obj_t * ui_ImageWiFi = NULL;
lv_obj_t * ui_ImageGPS = NULL;
lv_obj_t * ui_ImageServerOn = NULL;
lv_obj_t * ui_ImageCat = NULL;
lv_obj_t * ui_ImageESPConnect = NULL;

lv_obj_t * ui_ContainerReFuel = NULL;
lv_obj_t * ui_ContainerClimat = NULL;
lv_obj_t * ui_ArcVolume = NULL;

// ============ ВНУТРЕННИЕ СТРУКТУРЫ ============
typedef struct {
    lv_obj_t * obj;
    lv_anim_t anim_move;
    lv_anim_t anim_fade;
    lv_point_t start;
    lv_point_t finish;
    bool reverse_anim;
} fly_diode_t;

typedef struct {
    lv_obj_t * line;
    uint16_t value;
    int fly_diode_index;
    int orig_fly_diode_index;
    lv_obj_t ** label;
} tick_info_t;

typedef struct {
    lv_timer_t * timer;
    int center_idx;
    int step;
    bool active;
} wave_state_t;

// ============ СТАТИЧЕСКИЕ ГЛОБАЛЬНЫЕ ОБЪЕКТЫ ============
static fly_diode_t fly_diodes[FLY_DIODES_COUNT];
static lv_obj_t * speed_beacon = NULL;
static lv_obj_t * rpm_beacon = NULL;
static lv_obj_t * labels[LABEL_COUNT];
static lv_obj_t * dyn_speed_segments[3];
static lv_obj_t * dyn_rpm_segments[3];
static tick_info_t speed_ticks[7 + 7 + 13];
static tick_info_t rpm_ticks[7 + 7 + 13];
static int num_speed_ticks = 0;
static int num_rpm_ticks = 0;

static lv_obj_t * ind_coolant_temp_line = NULL;
static lv_obj_t * ind_fan_speed_line = NULL;
static lv_obj_t * ind_inst_fuel_line_left = NULL;
static lv_obj_t * ind_inst_fuel_line_right = NULL;
static lv_obj_t * fuel_lines[FUEL_SEGMENTS_COUNT];

static uint16_t cur_speed = 0;
static uint16_t cur_rpm = 0;
static int16_t  cur_temp = 0;
static uint8_t  cur_fan = 0;
static uint8_t  cur_fuel_rate = 0;
static uint16_t cur_fuel_level = 550;

static bool speed_seg1_fixed = false;
static bool speed_seg2_fixed = false;
static bool rpm_seg1_fixed = false;
static bool rpm_seg2_fixed = false;

static wave_state_t speed_wave = {NULL, 0, 0, false};
static wave_state_t rpm_wave = {NULL, 0, 0, false};

static lv_timer_t * salvo_timer = NULL;
static uint16_t speed_salvo_active = 0;
static uint16_t tach_salvo_active = 0;

static lv_obj_t * speed_shadow_lines[4];
static lv_obj_t * tach_shadow_lines[4];
static lv_obj_t * event_indicator_speed = NULL;
static lv_obj_t * event_indicator_tach = NULL;

/* Четыре диагонали вокруг шкалы топлива — индикатор передачи АКПП.
 * Порядок «слева направо»: внешняя левая, внутренняя левая,
 * внутренняя правая, внешняя правая. */
static lv_obj_t * gear_lines[4];

static lv_timer_t * hide_timer = NULL;
static lv_anim_t volume_anim;

/* ---------- Обёртки для анимации прозрачности (LVGL 9.x) ---------- */
static void set_opa_cb(void * var, int32_t value) {
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, LV_PART_MAIN);
}

static void del_opa_anim(void * var) {
    lv_anim_del((lv_obj_t *)var, set_opa_cb);
}

// ============ МАССИВ КООРДИНАТ ШКАЛЫ СПИДОМЕТРА ============
static EXT_RAM_BSS_ATTR const float speed_coords[131][2] = {
    {395.53, 513.00}, {391.78, 513.00}, {387.98, 513.00}, {384.18, 513.00}, {380.38, 513.00}, {376.77, 513.00},
    {373.35, 513.00}, {369.92, 513.00}, {366.50, 513.00}, {363.07, 513.00}, {359.65, 513.00},
    {356.60, 513.00}, {353.54, 513.00}, {350.49, 513.00}, {347.43, 513.00}, {344.38, 513.00},
    {341.19, 513.00}, {338.01, 513.00}, {334.82, 513.00}, {331.64, 513.00}, {328.45, 513.00},
    {324.28, 513.00}, {320.11, 513.00}, {315.93, 513.00}, {311.76, 513.00}, {307.59, 513.00},
    {303.79, 513.00}, {299.98, 513.00}, {296.18, 513.00}, {292.37, 513.00}, {288.57, 513.00},
    {284.70, 513.00}, {280.83, 513.00}, {276.97, 513.00}, {273.10, 513.00}, {269.23, 513.00},
    {264.93, 513.00}, {260.63, 513.00}, {256.33, 513.00}, {252.03, 513.00}, {247.73, 513.00},
    {241.88, 513.00}, {236.02, 513.00}, {230.17, 513.00}, {224.31, 513.00}, {218.46, 513.00},
    {211.97, 513.00}, {205.48, 513.00}, {198.99, 513.00}, {192.50, 513.00}, {186.01, 513.00},
    {178.19, 513.00}, {170.38, 513.00}, {162.56, 513.00}, {154.75, 513.00}, {146.93, 513.00},
    {141.16, 510.77}, {135.38, 508.55}, {129.61, 506.32}, {123.83, 504.10}, {118.06, 501.87},
    {114.50, 499.20}, {110.94, 496.52}, {107.37, 493.85}, {103.81, 491.17}, {100.25, 488.50},
    {96.61, 485.77}, {92.97, 483.03}, {89.33, 480.30}, {85.69, 477.56}, {82.05, 474.83},
    {79.86, 471.91}, {77.67, 468.98}, {75.49, 466.06}, {73.30, 463.13}, {71.11, 460.21},
    {69.41, 457.10}, {67.72, 454.00}, {66.02, 450.89}, {64.33, 447.79}, {62.63, 444.68},
    {61.05, 441.78}, {59.46, 438.88}, {57.88, 435.99}, {56.29, 433.09}, {54.71, 430.19},
    {53.10, 427.24}, {51.49, 424.28}, {49.87, 421.33}, {48.26, 418.37}, {46.65, 415.42},
    {44.90, 412.21}, {43.15, 409.00}, {41.39, 405.80}, {39.64, 402.59}, {37.89, 399.38},
    {36.27, 396.42}, {34.66, 393.46}, {33.04, 390.50}, {31.43, 387.54}, {29.81, 384.58},
    {28.73, 382.60}, {27.65, 380.63}, {26.57, 378.65}, {25.49, 376.68}, {24.41, 374.70},
    {23.49, 373.01}, {22.56, 371.32}, {21.64, 369.63}, {20.71, 367.93}, {19.79, 366.24},
    {18.81, 364.45}, {17.83, 362.66}, {16.86, 360.86}, {15.88, 359.07}, {14.90, 357.28},
    {14.01, 355.66}, {13.13, 354.04}, {12.24, 352.41}, {11.36, 350.79}, {10.47, 349.17},
    {9.53, 347.46}, {8.60, 345.74}, {7.66, 344.03}, {6.73, 342.31}, {5.79, 340.60},
    {4.70, 338.60}, {3.60, 336.59}, {2.51, 334.59}, {1.41, 332.58}, {0.32, 330.58}
};

// ============ ТРАЕКТОРИИ ДИОДОВ ============
static EXT_RAM_BSS_ATTR const struct {
    float start_x, start_y;
    float finish_x, finish_y;
} fly_trajectories[FLY_DIODES_COUNT] = {
    { 395.53, 513.00, 512.0, 345.81 },
    { 328.45, 513.00, 512.0, 311.09 },
    { 247.73, 513.00, 512.0, 300.49 },
    { 118.06, 501.87, 512.0, 279.50 },
    { 62.63, 444.68, 512.0, 270.62 },
    { 29.81, 384.58, 512.0, 257.88 },
    { 10.47, 349.17, 512.0, 255.51 },
    { 359.65, 513.00, 512.0, 325.67 },
    { 288.57, 513.00, 512.0, 304.11 },
    { 186.01, 513.00, 512.0, 293.73 },
    { 82.05, 474.83, 512.0, 275.33 },
    { 46.65, 415.42, 512.0, 262.31 },
    { 19.79, 366.24, 512.0, 252.43 },
    { 0.32, 330.58, 512.0, 250.72 },
    { 628.47, 513.00, 512.0, 345.81 },
    { 695.55, 513.00, 512.0, 311.09 },
    { 776.27, 513.00, 512.0, 300.49 },
    { 905.94, 501.87, 512.0, 279.50 },
    { 961.37, 444.68, 512.0, 270.62 },
    { 994.19, 384.58, 512.0, 257.88 },
    { 1013.53, 349.17, 512.0, 255.51 },
    { 664.35, 513.00, 512.0, 325.67 },
    { 735.43, 513.00, 512.0, 304.11 },
    { 837.99, 513.00, 512.0, 293.73 },
    { 941.95, 474.83, 512.0, 275.33 },
    { 977.35, 415.42, 512.0, 262.31 },
    { 1004.21, 366.24, 512.0, 252.43 },
    { 1023.68, 330.58, 512.0, 250.72 }
};

// ============ СТИЛИ ============
static lv_style_t style_contour, style_shadow;
static lv_style_t style_tick_long, style_tick_medium, style_tick_short;
static lv_style_t style_indicator_bright, style_top, style_fuel;
static lv_style_t style_contour_dim, style_tick_long_dim, style_tick_medium_dim;
static lv_style_t style_tick_short_dim, style_indicator_dim, style_fuel_dim;

/* ---------- Функции анимации громкости ---------- */
static void volume_anim_hide_cb(lv_anim_t * a) {
    lv_obj_t * arc = (lv_obj_t *)a->var;
    lv_obj_add_flag(arc, LV_OBJ_FLAG_HIDDEN);
    /* nvs: позже */
    /* sound_player_stop(); */   // остановить тестовую музыку
    if (hide_timer) {
        lv_timer_del(hide_timer);
        hide_timer = NULL;
    }
}
static void hide_timer_cb(lv_timer_t * t) {
    lv_anim_init(&volume_anim);
    lv_anim_set_var(&volume_anim, ui_ArcVolume);
    lv_anim_set_exec_cb(&volume_anim, set_opa_cb);
    lv_anim_set_values(&volume_anim, LV_OPA_100, LV_OPA_0);
    lv_anim_set_time(&volume_anim, 300);
    lv_anim_set_ready_cb(&volume_anim, (lv_anim_ready_cb_t)volume_anim_hide_cb);
    lv_anim_start(&volume_anim);
    hide_timer = NULL;
}

static void ui_event_cat_click(lv_event_t * e) {
    if (!ui_ArcVolume) return;

    if (!lv_obj_has_flag(ui_ArcVolume, LV_OBJ_FLAG_HIDDEN)) {
        if (hide_timer) {
            lv_timer_del(hide_timer);
            hide_timer = NULL;
        }
        del_opa_anim(ui_ArcVolume);
        lv_anim_init(&volume_anim);
        lv_anim_set_var(&volume_anim, ui_ArcVolume);
        lv_anim_set_exec_cb(&volume_anim, set_opa_cb);
        lv_anim_set_values(&volume_anim, lv_obj_get_style_opa(ui_ArcVolume, LV_PART_MAIN), LV_OPA_0);
        lv_anim_set_time(&volume_anim, 300);
        lv_anim_set_ready_cb(&volume_anim, (lv_anim_ready_cb_t)volume_anim_hide_cb);
        lv_anim_start(&volume_anim);
    } else {
        lv_obj_clear_flag(ui_ArcVolume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(ui_ArcVolume, LV_OPA_0, LV_PART_MAIN);
        del_opa_anim(ui_ArcVolume);
        lv_anim_init(&volume_anim);
        lv_anim_set_var(&volume_anim, ui_ArcVolume);
        lv_anim_set_exec_cb(&volume_anim, set_opa_cb);
        lv_anim_set_values(&volume_anim, LV_OPA_0, LV_OPA_100);
        lv_anim_set_time(&volume_anim, 300);
        lv_anim_start(&volume_anim);

        /* звук: позже */
        if (hide_timer) lv_timer_del(hide_timer);
        hide_timer = lv_timer_create(hide_timer_cb, 5000, NULL);
        lv_timer_set_repeat_count(hide_timer, 1);
    }
}

static void ui_event_volume_changed(lv_event_t * e) {
    static uint32_t last_call = 0;
    uint32_t now = lv_tick_get();
    if (now - last_call < 50) return;   // не чаще 50 мс
    last_call = now;

    lv_obj_t * arc = lv_event_get_target(e);
    int16_t vol = lv_arc_get_value(arc);
    /* звук: позже */

    if (hide_timer) {
        lv_timer_del(hide_timer);
        hide_timer = NULL;
    }
    hide_timer = lv_timer_create(hide_timer_cb, 5000, NULL);
    lv_timer_set_repeat_count(hide_timer, 1);
}
static void init_styles(void) {
    lv_style_init(&style_contour);
    lv_style_set_line_color(&style_contour, lv_color_hex(COLOR_CONTOUR));
    lv_style_set_line_width(&style_contour, LINE_W_CONTOUR);
    lv_style_set_line_rounded(&style_contour, true);

    lv_style_init(&style_shadow);
    lv_style_set_line_color(&style_shadow, lv_color_hex(COLOR_SHADOW));
    lv_style_set_line_width(&style_shadow, LINE_W_SHADOW);
    lv_style_set_line_rounded(&style_shadow, true);

    lv_style_init(&style_tick_long);
    lv_style_set_line_color(&style_tick_long, lv_color_hex(COLOR_TICK_LONG));
    lv_style_set_line_width(&style_tick_long, LINE_W_TICK_LONG);
    lv_style_set_line_rounded(&style_tick_long, true);

    lv_style_init(&style_tick_medium);
    lv_style_set_line_color(&style_tick_medium, lv_color_hex(COLOR_TICK_MEDIUM));
    lv_style_set_line_width(&style_tick_medium, LINE_W_TICK_MEDIUM);
    lv_style_set_line_rounded(&style_tick_medium, true);

    lv_style_init(&style_tick_short);
    lv_style_set_line_color(&style_tick_short, lv_color_hex(COLOR_TICK_SHORT));
    lv_style_set_line_width(&style_tick_short, LINE_W_TICK_SHORT);
    lv_style_set_line_rounded(&style_tick_short, true);

    lv_style_init(&style_indicator_bright);
    lv_style_set_line_color(&style_indicator_bright, lv_color_hex(COLOR_INDICATOR));
    lv_style_set_line_width(&style_indicator_bright, LINE_W_INDICATOR_BRIGHT);
    lv_style_set_line_rounded(&style_indicator_bright, true);

    lv_style_init(&style_top);
    lv_style_set_line_color(&style_top, lv_color_hex(COLOR_TOP_CONTOUR));
    lv_style_set_line_width(&style_top, LINE_W_TOP_CONTOUR);
    lv_style_set_line_rounded(&style_top, true);

    lv_style_init(&style_fuel);
    lv_style_set_line_color(&style_fuel, lv_color_hex(COLOR_FUEL));
    lv_style_set_line_width(&style_fuel, LINE_W_FUEL_MATRIX);
    lv_style_set_line_rounded(&style_fuel, true);

    lv_style_init(&style_contour_dim);
    lv_style_set_line_color(&style_contour_dim, lv_color_darken(lv_color_hex(COLOR_CONTOUR), DIM_FACTOR));
    lv_style_set_line_width(&style_contour_dim, LINE_W_CONTOUR);
    lv_style_set_line_rounded(&style_contour_dim, true);

    lv_style_init(&style_tick_long_dim);
    lv_style_set_line_color(&style_tick_long_dim, lv_color_darken(lv_color_hex(COLOR_TICK_LONG), DIM_FACTOR));
    lv_style_set_line_width(&style_tick_long_dim, LINE_W_TICK_LONG);
    lv_style_set_line_rounded(&style_tick_long_dim, true);

    lv_style_init(&style_tick_medium_dim);
    lv_style_set_line_color(&style_tick_medium_dim, lv_color_darken(lv_color_hex(COLOR_TICK_MEDIUM), DIM_FACTOR));
    lv_style_set_line_width(&style_tick_medium_dim, LINE_W_TICK_MEDIUM);
    lv_style_set_line_rounded(&style_tick_medium_dim, true);

    lv_style_init(&style_tick_short_dim);
    lv_style_set_line_color(&style_tick_short_dim, lv_color_darken(lv_color_hex(COLOR_TICK_SHORT), DIM_FACTOR));
    lv_style_set_line_width(&style_tick_short_dim, LINE_W_TICK_SHORT);
    lv_style_set_line_rounded(&style_tick_short_dim, true);

    lv_style_init(&style_indicator_dim);
    lv_style_set_line_color(&style_indicator_dim, lv_color_darken(lv_color_hex(COLOR_INDICATOR), DIM_FACTOR));
    lv_style_set_line_width(&style_indicator_dim, LINE_W_INDICATOR);
    lv_style_set_line_rounded(&style_indicator_dim, true);

    lv_style_init(&style_fuel_dim);
    lv_style_set_line_color(&style_fuel_dim, lv_color_darken(lv_color_hex(COLOR_FUEL), DIM_FACTOR));
    lv_style_set_line_width(&style_fuel_dim, LINE_W_FUEL_MATRIX);
    lv_style_set_line_rounded(&style_fuel_dim, true);
}

// ============ ДАННЫЕ МЕТОК ============
static EXT_RAM_BSS_ATTR const struct {
    int x, y;
    const char * text;
} label_data[LABEL_COUNT] = {
    {436, 455, "0"}, {380, 457, "20"}, {314, 460, "40"},
    {210, 450, "60"}, {154, 409, "80"}, {116, 362, "100"}, {87, 335, "120"},
    {588, 455, "0"}, {644, 457, "1"}, {710, 460, "2"},
    {814, 450, "3"}, {870, 409, "4"}, {908, 362, "5"}, {937, 335, "6"}
};

// ============ ВСПОМОГАТЕЛЬНЫЕ СТАТИЧЕСКИЕ ФУНКЦИИ ============
static lv_obj_t * create_line(lv_obj_t * parent, float x1, float y1, float x2, float y2,
                              lv_style_t * style)
{
    lv_obj_t * line = lv_line_create(parent);
    lv_point_precise_t *pts = lv_malloc(sizeof(lv_point_precise_t) * 2);
    if (pts == NULL) return line;
    pts[0].x = (lv_value_precise_t)x1; pts[0].y = (lv_value_precise_t)y1;
    pts[1].x = (lv_value_precise_t)x2; pts[1].y = (lv_value_precise_t)y2;
    lv_line_set_points(line, pts, 2);
    lv_obj_add_style(line, style, LV_PART_MAIN);
    lv_obj_set_user_data(line, pts);
    return line;
}

static void update_line_end(lv_obj_t * line, float x1, float y1, float x2, float y2)
{
    if (!line) return;
    lv_point_precise_t *pts = (lv_point_precise_t *)lv_obj_get_user_data(line);
    if (pts == NULL) return;
    pts[0].x = (lv_value_precise_t)x1; pts[0].y = (lv_value_precise_t)y1;
    pts[1].x = (lv_value_precise_t)x2; pts[1].y = (lv_value_precise_t)y2;
    lv_line_set_points(line, pts, 2);
    lv_obj_invalidate(line);
}

static lv_obj_t * create_diode(lv_obj_t * parent, int size, lv_color_t color, int aura)
{
    lv_obj_t * led = lv_led_create(parent);
    lv_obj_set_size(led, size, size);
    lv_led_set_color(led, color);
    lv_obj_set_style_radius(led, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(led, color, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(led, aura, LV_PART_MAIN);
    lv_obj_set_style_shadow_spread(led, aura / 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(led, 255, LV_PART_MAIN);
    lv_obj_set_style_border_width(led, 0, LV_PART_MAIN);
    lv_led_off(led);
    return led;
}

static void move_diode(lv_obj_t * diode, int x, int y)
{
    lv_obj_set_pos(diode, x - FLY_DIODE_SIZE / 2, y - FLY_DIODE_SIZE / 2);
}

// --- Колбеки анимаций ---
static void fly_anim_ready_cb(lv_anim_t * anim)
{
    lv_obj_t * diode = (lv_obj_t *)anim->var;
    for (int i = 0; i < FLY_DIODES_COUNT; i++) {
        if (fly_diodes[i].obj == diode) {
            fly_diode_t *fd = &fly_diodes[i];
            if (fd->reverse_anim) {
                lv_led_off(diode);
                lv_obj_add_flag(diode, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_shadow_width(diode, FLY_AURA_MAX, LV_PART_MAIN);
                lv_obj_set_style_shadow_opa(diode, 255, LV_PART_MAIN);
                fd->reverse_anim = false;
            } else {
                lv_led_off(diode);
                lv_obj_add_flag(diode, LV_OBJ_FLAG_HIDDEN);
                if (ANIM_MODE != ANIM_MODE_SINGLE) move_diode(diode, fd->start.x, fd->start.y);
                lv_obj_set_style_shadow_width(diode, FLY_AURA_MAX, LV_PART_MAIN);
                lv_obj_set_style_shadow_opa(diode, 255, LV_PART_MAIN);
            }
            break;
        }
    }
}
void fiona_set_cat_mode(uint8_t mode) {
    static const lv_image_dsc_t* cat_images[4] = {
        &ui_img_red_cat_png,    // 0 – авария
        &ui_img_green_cat_png,  // 1 – Normal
        &ui_img_yellow_cat_png, // 2 – City
        &ui_img_cyan_cat_png    // 3 – Highway
    };
    if (ui_ImageCat && mode < 4) {
        lv_image_set_src(ui_ImageCat, cat_images[mode]);
        lv_obj_remove_flag(ui_ImageCat, LV_OBJ_FLAG_HIDDEN);
    }
}
static void fly_fade_cb(void * var, int32_t value)
{
    lv_obj_t * diode = (lv_obj_t *)var;
    lv_obj_set_style_shadow_width(diode, value, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(diode, value * 255 / FLY_AURA_MAX, LV_PART_MAIN);
}

static void fly_move_cb(void * var, int32_t value)
{
    lv_obj_t * diode = (lv_obj_t *)var;
    int idx = -1;
    for (int i = 0; i < FLY_DIODES_COUNT; i++) {
        if (fly_diodes[i].obj == diode) { idx = i; break; }
    }
    if (idx < 0) return;
    float progress = (float)value / 1024.0f;
    float x = fly_diodes[idx].start.x + (fly_diodes[idx].finish.x - fly_diodes[idx].start.x) * progress;
    float y = fly_diodes[idx].start.y + (fly_diodes[idx].finish.y - fly_diodes[idx].start.y) * progress;
    move_diode(diode, (int)x, (int)y);
}

static uint32_t calc_flight_duration(int diode_idx)
{
    uint32_t max_val, cur_val;
    if (ANIM_MODE == ANIM_MODE_SALVO) {
        max_val = FIONA_SPEED_MAX;
        cur_val = cur_speed;
    } else {
        if (diode_idx < 14) { max_val = FIONA_SPEED_MAX; cur_val = cur_speed; }
        else               { max_val = FIONA_RPM_MAX; cur_val = cur_rpm; }
    }
    if (cur_val > max_val) cur_val = max_val;
    uint32_t duration = FLY_DURATION_AT_ZERO - (uint32_t)(1300.0f * cur_val / max_val);
    if (duration < FLY_DURATION_AT_MAX) duration = FLY_DURATION_AT_MAX;
    return duration;
}

static void launch_fly_diode(int idx)
{
    if (idx < 0 || idx >= FLY_DIODES_COUNT) return;
    fly_diode_t *fd = &fly_diodes[idx];
    fd->reverse_anim = false;
    uint32_t flight_time = calc_flight_duration(idx);

    lv_obj_remove_flag(fd->obj, LV_OBJ_FLAG_HIDDEN);
    move_diode(fd->obj, fd->start.x, fd->start.y);
    lv_led_on(fd->obj);
    lv_obj_set_style_shadow_width(fd->obj, FLY_AURA_MAX, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(fd->obj, 255, LV_PART_MAIN);

    lv_anim_init(&fd->anim_move);
    lv_anim_set_var(&fd->anim_move, fd->obj);
    lv_anim_set_exec_cb(&fd->anim_move, fly_move_cb);
    lv_anim_set_values(&fd->anim_move, 0, 1024);
    lv_anim_set_time(&fd->anim_move, flight_time);
    lv_anim_set_ready_cb(&fd->anim_move, fly_anim_ready_cb);
    lv_anim_start(&fd->anim_move);

    lv_anim_init(&fd->anim_fade);
    lv_anim_set_var(&fd->anim_fade, fd->obj);
    lv_anim_set_exec_cb(&fd->anim_fade, fly_fade_cb);
    lv_anim_set_values(&fd->anim_fade, FLY_AURA_MAX, 0);
    lv_anim_set_time(&fd->anim_fade, flight_time);
    lv_anim_start(&fd->anim_fade);
}

static void return_fly_diode(int idx)
{
    if (idx < 0 || idx >= FLY_DIODES_COUNT) return;
    fly_diode_t *fd = &fly_diodes[idx];
    fd->reverse_anim = true;
    lv_obj_remove_flag(fd->obj, LV_OBJ_FLAG_HIDDEN);
    move_diode(fd->obj, fd->finish.x, fd->finish.y);
    lv_led_on(fd->obj);
    lv_obj_set_style_shadow_width(fd->obj, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(fd->obj, 0, LV_PART_MAIN);
    lv_anim_init(&fd->anim_move);
    lv_anim_set_var(&fd->anim_move, fd->obj);
    lv_anim_set_exec_cb(&fd->anim_move, fly_move_cb);
    lv_anim_set_values(&fd->anim_move, 1024, 0);
    lv_anim_set_time(&fd->anim_move, FLY_ANIM_BACK_DURATION);
    lv_anim_set_ready_cb(&fd->anim_move, fly_anim_ready_cb);
    lv_anim_start(&fd->anim_move);
    lv_anim_init(&fd->anim_fade);
    lv_anim_set_var(&fd->anim_fade, fd->obj);
    lv_anim_set_exec_cb(&fd->anim_fade, fly_fade_cb);
    lv_anim_set_values(&fd->anim_fade, 0, FLY_AURA_MAX);
    lv_anim_set_time(&fd->anim_fade, FLY_ANIM_BACK_DURATION);
    lv_anim_start(&fd->anim_fade);
}

static bool is_diode_ready(int diode_idx)
{
    if (diode_idx < 0 || diode_idx >= FLY_DIODES_COUNT) return false;
    fly_diode_t *fd = &fly_diodes[diode_idx];
    return (lv_obj_has_flag(fd->obj, LV_OBJ_FLAG_HIDDEN) && !fd->reverse_anim);
}

static void wave_timer_cb(lv_timer_t * timer)
{
    wave_state_t *wave = (wave_state_t *)lv_timer_get_user_data(timer);
    if (!wave || !wave->active) { lv_timer_del(timer); wave->timer = NULL; wave->active = false; return; }
    tick_info_t *ticks = (wave == &speed_wave) ? speed_ticks : rpm_ticks;
    int idx1 = wave->center_idx - wave->step;
    int idx2 = wave->center_idx + wave->step;
    if (idx1 >= 0 && idx1 < 14) {
        int d = ticks[idx1].orig_fly_diode_index;
        if (d >= 0 && is_diode_ready(d)) launch_fly_diode(d);
    }
    if (idx2 >= 0 && idx2 < 14 && idx1 != idx2) {
        int d = ticks[idx2].orig_fly_diode_index;
        if (d >= 0 && is_diode_ready(d)) launch_fly_diode(d);
    }
    wave->step++;
    if (idx1 < 0 && idx2 >= 14) { lv_timer_del(timer); wave->timer = NULL; wave->active = false; }
}

static void start_wave(wave_state_t *wave, int center_tick_idx)
{
    if (!wave || wave->active) return;
    wave->center_idx = center_tick_idx;
    wave->step = 0;
    wave->active = true;
    wave->timer = lv_timer_create(wave_timer_cb, WAVE_INTERVAL_MS, wave);
}

static void fire_salvo(void)
{
    for (int i = 0; i < SALVO_DIODES_PER_SCALE; i++) {
        if (speed_salvo_active & (1 << i)) {
            int d = speed_ticks[i].orig_fly_diode_index;
            if (d >= 0 && is_diode_ready(d)) launch_fly_diode(d);
        }
    }
    for (int i = 0; i < SALVO_DIODES_PER_SCALE; i++) {
        if (tach_salvo_active & (1 << i)) {
            int d = rpm_ticks[i].orig_fly_diode_index;
            if (d >= 0 && is_diode_ready(d)) launch_fly_diode(d);
        }
    }
}

static void salvo_timer_cb(lv_timer_t * timer) { fire_salvo(); }
static void ensure_salvo_timer(void) { if (!salvo_timer) salvo_timer = lv_timer_create(salvo_timer_cb, SALVO_INTERVAL_MS, NULL); }
static void stop_salvo_timer(void) { if (salvo_timer) { lv_timer_del(salvo_timer); salvo_timer = NULL; } }

static void set_tick_brightness(tick_info_t * tick, bool bright)
{
    if (!tick->line) return;
    lv_color_t color = lv_color_hex(COLOR_TICK_LONG);
    if (bright) {
        lv_obj_set_style_line_color(tick->line, color, LV_PART_MAIN);
        lv_obj_set_style_line_opa(tick->line, LV_OPA_100, LV_PART_MAIN);
    } else {
        lv_obj_set_style_line_color(tick->line, lv_color_darken(color, DIM_FACTOR), LV_PART_MAIN);
        lv_obj_set_style_line_opa(tick->line, LV_OPA_100, LV_PART_MAIN);
    }
    if (tick->label && *(tick->label)) {
        lv_obj_set_style_text_color(*(tick->label), bright ? color : lv_color_darken(color, DIM_FACTOR), LV_PART_MAIN);
    }
}

// ============ ИНДИКАТОРЫ ============
static void update_indicator_line(lv_obj_t * line, float start_x, float start_y,
                                  float end_x, float end_y, float min_len)
{
    if (!line) return;
    float dx = end_x - start_x, dy = end_y - start_y;
    float len = sqrtf(dx*dx + dy*dy);
    if (len <= min_len) update_line_end(line, start_x, start_y, start_x, start_y);
    else update_line_end(line, start_x, start_y, end_x, end_y);
}

static void update_coolant_temp_indicator(void) {
    if (!ind_coolant_temp_line) return;
    float ratio = (cur_temp - FIONA_COOLANT_TEMP_MIN) / (float)(FIONA_COOLANT_TEMP_MAX - FIONA_COOLANT_TEMP_MIN);
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;
    float start_x = IND_COOLANT_TEMP_RIGHT_X, start_y = IND_COOLANT_TEMP_Y_RIGHT;
    float end_x = IND_COOLANT_TEMP_RIGHT_X - (IND_COOLANT_TEMP_RIGHT_X - IND_COOLANT_TEMP_LEFT_X) * ratio;
    float end_y = IND_COOLANT_TEMP_Y_RIGHT + (IND_COOLANT_TEMP_Y_LEFT - IND_COOLANT_TEMP_Y_RIGHT) * ratio;
    update_indicator_line(ind_coolant_temp_line, start_x, start_y, end_x, end_y, (float)LINE_W_INDICATOR_BRIGHT);

    if (ui_LabelTempNum) {
        char buf[16];
        snprintf(buf, sizeof(buf), "t%d°С", cur_temp);
        lv_label_set_text(ui_LabelTempNum, buf);
    }
}

static void update_fan_speed_indicator(void) {
    if (!ind_fan_speed_line) return;
    float ratio = cur_fan / (float)FIONA_FAN_SPEED_MAX;
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;
    float start_x = IND_FAN_SPEED_LEFT_X, start_y = IND_FAN_SPEED_Y_LEFT;
    float end_x = IND_FAN_SPEED_LEFT_X + (IND_FAN_SPEED_RIGHT_X - IND_FAN_SPEED_LEFT_X) * ratio;
    float end_y = IND_FAN_SPEED_Y_LEFT + (IND_FAN_SPEED_Y_RIGHT - IND_FAN_SPEED_Y_LEFT) * ratio;
    update_indicator_line(ind_fan_speed_line, start_x, start_y, end_x, end_y, (float)LINE_W_INDICATOR_BRIGHT);

    if (ui_LabelVentPWM) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%u", cur_fan);
        lv_label_set_text(ui_LabelVentPWM, buf);
    }
}

static void update_instant_fuel_indicator(void) {
    if (!ind_inst_fuel_line_left || !ind_inst_fuel_line_right) return;
    float ratio = cur_fuel_rate / (float)FIONA_INST_FUEL_MAX;
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;
    float total_len = (IND_INST_FUEL_RIGHT_X - IND_INST_FUEL_LEFT_X) / 2.0f;
    float len = total_len * ratio;
    float center_x = (IND_INST_FUEL_LEFT_X + IND_INST_FUEL_RIGHT_X) / 2.0f;
    update_line_end(ind_inst_fuel_line_left, center_x, IND_INST_FUEL_Y, center_x - len, IND_INST_FUEL_Y);
    update_line_end(ind_inst_fuel_line_right, center_x, IND_INST_FUEL_Y, center_x + len, IND_INST_FUEL_Y);
}

static void update_fuel_gauge(void) {
    int total_on = (cur_fuel_level * FUEL_TOTAL_LENGTH) / FUEL_TANK_CAPACITY_X10;
    int seg_lengths[FUEL_SEGMENTS_COUNT] = {126,113,101,88,75,63,50,37,25,12};
    float seg_y[FUEL_SEGMENTS_COUNT] = {543,526.1,509.2,492.3,475.4,458.6,441.7,424.8,407.9,391};
    float seg_x_left[FUEL_SEGMENTS_COUNT]  = {452,458.3,464.7,471,477.3,483.7,490,496.3,502.6,509};
    float seg_x_right[FUEL_SEGMENTS_COUNT] = {572,565.7,559.3,553,546.7,540.3,534,527.7,521.4,515};
    int remaining = total_on;

    for (int i = 0; i < FUEL_SEGMENTS_COUNT; i++) {
        float center = (seg_x_left[i] + seg_x_right[i]) / 2.0f;
        if (remaining >= seg_lengths[i]) {
            update_line_end(fuel_lines[i], seg_x_left[i], seg_y[i], seg_x_right[i], seg_y[i]);
            remaining -= seg_lengths[i];
        } else if (remaining > 0) {
            float half = remaining / 2.0f;
            update_line_end(fuel_lines[i], center - half, seg_y[i], center + half, seg_y[i]);
            remaining = 0;
        } else {
            update_line_end(fuel_lines[i], center, seg_y[i], center, seg_y[i]);
        }
    }

    int fuel_liters = cur_fuel_level / 10;
    uint32_t color;
    if (fuel_liters <= FUEL_RED_THRESHOLD) {
        color = COLOR_RED;
    } else if (fuel_liters <= FUEL_YELLOW_THRESHOLD) {
        color = COLOR_YELLOW;
    } else {
        color = COLOR_GREEN;
    }

    for (int i = 0; i < FUEL_SEGMENTS_COUNT; i++) {
        lv_obj_set_style_line_color(fuel_lines[i], lv_color_hex(color), LV_PART_MAIN);
    }

    int top_visible = -1;
    for (int i = FUEL_SEGMENTS_COUNT - 1; i >= 0; i--) {
        lv_point_precise_t *pts = (lv_point_precise_t *)lv_obj_get_user_data(fuel_lines[i]);
        if (pts && (pts[0].x != pts[1].x || pts[0].y != pts[1].y)) {
            top_visible = i;
            break;
        }
    }

    if (ui_LabelFuel) {
        if (top_visible >= 0) {
            lv_obj_set_pos(ui_LabelFuel, 495, (int)(seg_y[top_visible]) - 41);
            lv_obj_remove_flag(ui_LabelFuel, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui_LabelFuel, LV_OBJ_FLAG_HIDDEN);
        }
        char buf[8];
        snprintf(buf, sizeof(buf), "%02d", fuel_liters);
        lv_label_set_text(ui_LabelFuel, buf);
        lv_obj_set_style_text_color(ui_LabelFuel, lv_color_hex(color), LV_PART_MAIN);
    }
}

static float calc_dist(float x, float y, bool is_tach)
{
    if (is_tach) {
        if (x <= TACH_X2_START) return x - TACH_X1_START;
        else if (x <= TACH_X3_START) {
            float dx = x - TACH_X2_START, dy = y - TACH_Y2_START;
            return TACH_L1 + sqrtf(dx*dx + dy*dy);
        } else {
            float dx = x - TACH_X3_START, dy = y - TACH_Y3_START;
            return TACH_L1 + TACH_L2 + sqrtf(dx*dx + dy*dy);
        }
    } else {
        if (x >= SP_X2_START) return SP_X1_START - x;
        else if (x >= SP_X3_START) {
            float dx = SP_X2_START - x, dy = y - SP_Y2_START;
            return SP_L1 + sqrtf(dx*dx + dy*dy);
        } else {
            float dx = SP_X3_START - x, dy = y - SP_Y3_START;
            return SP_L1 + SP_L2 + sqrtf(dx*dx + dy*dy);
        }
    }
}

static void update_scale(float dist, lv_obj_t *segments[3], lv_obj_t *beacon,
                         float x1_start, float y1_start, float x2_start, float y2_start,
                         float x3_start, float y3_start, float x3_end, float y3_end,
                         float L1, float L2, float L3, int dir_sign,
                         bool *seg1_fixed, bool *seg2_fixed)
{
    if (!segments || !beacon) return;
    float head_x = 0, head_y = 0;
    float min_seg_len = (float)LINE_W_CONTOUR;

    if (dist <= 0) {
        if (segments[0]) update_line_end(segments[0], x1_start, y1_start, x1_start, y1_start);
        if (segments[1]) update_line_end(segments[1], x2_start, y2_start, x2_start, y2_start);
        if (segments[2]) update_line_end(segments[2], x3_start, y3_start, x3_start, y3_start);
        head_x = x1_start; head_y = y1_start;
        *seg1_fixed = false; *seg2_fixed = false;
    } else if (dist <= L1) {
        float seg1_end_x = x1_start + dir_sign * dist;
        if (fabsf(dist) < min_seg_len) update_line_end(segments[0], x1_start, y1_start, x1_start, y1_start);
        else update_line_end(segments[0], x1_start, y1_start, seg1_end_x, y1_start);
        update_line_end(segments[1], x2_start, y2_start, x2_start, y2_start);
        update_line_end(segments[2], x3_start, y3_start, x3_start, y3_start);
        head_x = seg1_end_x; head_y = y1_start;
        *seg1_fixed = false; *seg2_fixed = false;
    } else if (dist <= L1 + L2) {
        if (!*seg1_fixed) { update_line_end(segments[0], x1_start, y1_start, x2_start, y1_start); *seg1_fixed = true; }
        float d2 = dist - L1, ratio = d2 / L2;
        float seg2_end_x = x2_start + (x3_start - x2_start) * ratio;
        float seg2_end_y = y2_start + (y3_start - y2_start) * ratio;
        float seg2_len = sqrtf((seg2_end_x - x2_start)*(seg2_end_x - x2_start) + (seg2_end_y - y2_start)*(seg2_end_y - y2_start));
        if (seg2_len < min_seg_len) update_line_end(segments[1], x2_start, y2_start, x2_start, y2_start);
        else update_line_end(segments[1], x2_start, y2_start, seg2_end_x, seg2_end_y);
        update_line_end(segments[2], x3_start, y3_start, x3_start, y3_start);
        head_x = seg2_end_x; head_y = seg2_end_y;
        *seg2_fixed = false;
    } else {
        if (!*seg1_fixed) { update_line_end(segments[0], x1_start, y1_start, x2_start, y1_start); *seg1_fixed = true; }
        if (!*seg2_fixed) { update_line_end(segments[1], x2_start, y2_start, x3_start, y3_start); *seg2_fixed = true; }
        float d3 = dist - L1 - L2; if (d3 > L3) d3 = L3;
        float ratio = d3 / L3;
        float seg3_end_x = x3_start + (x3_end - x3_start) * ratio;
        float seg3_end_y = y3_start + (y3_end - y3_start) * ratio;
        float seg3_len = sqrtf((seg3_end_x - x3_start)*(seg3_end_x - x3_start) + (seg3_end_y - y3_start)*(seg3_end_y - y3_start));
        if (seg3_len < min_seg_len) update_line_end(segments[2], x3_start, y3_start, x3_start, y3_start);
        else update_line_end(segments[2], x3_start, y3_start, seg3_end_x, seg3_end_y);
        head_x = seg3_end_x; head_y = seg3_end_y;
    }
    move_diode(beacon, (int)head_x, (int)head_y);
    lv_led_on(beacon);
}

static void update_speed_ticks(void) {
    for (int i = 0; i < num_speed_ticks; i++) {
        bool bright = (cur_speed >= speed_ticks[i].value);
        if (bright && speed_ticks[i].fly_diode_index >= 0) {
            switch (ANIM_MODE) {
                case ANIM_MODE_SINGLE: launch_fly_diode(speed_ticks[i].fly_diode_index); speed_ticks[i].fly_diode_index = -1; break;
                case ANIM_MODE_WAVE: if (i < 14) { speed_ticks[i].fly_diode_index = -1; start_wave(&speed_wave, i); } break;
                case ANIM_MODE_SALVO: if (i < 14) { speed_ticks[i].fly_diode_index = -1; speed_salvo_active |= (1 << i); ensure_salvo_timer(); fire_salvo(); } break;
            }
        } else if (!bright) {
            switch (ANIM_MODE) {
                case ANIM_MODE_SINGLE:
                    if (speed_ticks[i].fly_diode_index == -1 && speed_ticks[i].orig_fly_diode_index >= 0) { return_fly_diode(speed_ticks[i].orig_fly_diode_index); speed_ticks[i].fly_diode_index = speed_ticks[i].orig_fly_diode_index; }
                    break;
                case ANIM_MODE_WAVE: speed_ticks[i].fly_diode_index = speed_ticks[i].orig_fly_diode_index; break;
                case ANIM_MODE_SALVO:
                    if (i < 14) { speed_ticks[i].fly_diode_index = speed_ticks[i].orig_fly_diode_index; speed_salvo_active &= ~(1 << i); if (speed_salvo_active == 0 && tach_salvo_active == 0) stop_salvo_timer(); }
                    break;
            }
        }
        set_tick_brightness(&speed_ticks[i], bright);
    }
}

static void update_rpm_ticks(void) {
    for (int i = 0; i < num_rpm_ticks; i++) {
        bool bright = (cur_rpm >= rpm_ticks[i].value);
        if (bright && rpm_ticks[i].fly_diode_index >= 0) {
            switch (ANIM_MODE) {
                case ANIM_MODE_SINGLE: launch_fly_diode(rpm_ticks[i].fly_diode_index); rpm_ticks[i].fly_diode_index = -1; break;
                case ANIM_MODE_WAVE: if (i < 14) { rpm_ticks[i].fly_diode_index = -1; start_wave(&rpm_wave, i); } break;
                case ANIM_MODE_SALVO: if (i < 14) { rpm_ticks[i].fly_diode_index = -1; tach_salvo_active |= (1 << i); ensure_salvo_timer(); fire_salvo(); } break;
            }
        } else if (!bright) {
            switch (ANIM_MODE) {
                case ANIM_MODE_SINGLE:
                    if (rpm_ticks[i].fly_diode_index == -1 && rpm_ticks[i].orig_fly_diode_index >= 0) { return_fly_diode(rpm_ticks[i].orig_fly_diode_index); rpm_ticks[i].fly_diode_index = rpm_ticks[i].orig_fly_diode_index; }
                    break;
                case ANIM_MODE_WAVE: rpm_ticks[i].fly_diode_index = rpm_ticks[i].orig_fly_diode_index; break;
                case ANIM_MODE_SALVO:
                    if (i < 14) { rpm_ticks[i].fly_diode_index = rpm_ticks[i].orig_fly_diode_index; tach_salvo_active &= ~(1 << i); if (speed_salvo_active == 0 && tach_salvo_active == 0) stop_salvo_timer(); }
                    break;
            }
        }
        set_tick_brightness(&rpm_ticks[i], bright);
    }
}

// ============ ПУБЛИЧНЫЕ ФУНКЦИИ ============
void fiona_set_speed(uint16_t speed) {
    if (ui_LabelSpeedDigit) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%03u", speed);
        lv_label_set_text(ui_LabelSpeedDigit, buf);
    }

    if (speed > FIONA_SPEED_MAX) speed = FIONA_SPEED_MAX;
    cur_speed = (uint8_t)speed;

    float head_x = speed_coords[cur_speed][0], head_y = speed_coords[cur_speed][1];
    float dist = calc_dist(head_x, head_y, false);
    update_scale(dist, dyn_speed_segments, speed_beacon, SP_X1_START, SP_Y1_START, SP_X2_START, SP_Y2_START,
                 SP_X3_START, SP_Y3_START, SP_X3_END, SP_Y3_END, SP_L1, SP_L2, SP_L3, -1, &speed_seg1_fixed, &speed_seg2_fixed);
    update_speed_ticks();
}

void fiona_set_rpm(uint16_t rpm)
{
    if (rpm > FIONA_RPM_MAX) rpm = FIONA_RPM_MAX;
    cur_rpm = rpm;

    uint8_t idx = (uint8_t)((uint32_t)rpm * FIONA_SPEED_MAX / FIONA_RPM_MAX);
    float head_x = 1024.0f - speed_coords[idx][0], head_y = speed_coords[idx][1];
    float dist = calc_dist(head_x, head_y, true);
    update_scale(dist, dyn_rpm_segments, rpm_beacon, TACH_X1_START, TACH_Y1_START, TACH_X2_START, TACH_Y2_START,
                 TACH_X3_START, TACH_Y3_START, TACH_X3_END, TACH_Y3_END, TACH_L1, TACH_L2, TACH_L3, +1, &rpm_seg1_fixed, &rpm_seg2_fixed);
    update_rpm_ticks();

    if (ui_LabelTaho) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%u", rpm);
        lv_label_set_text(ui_LabelTaho, buf);
    }
}

void fiona_set_coolant_temp(int16_t temp) {
    if (temp < FIONA_COOLANT_TEMP_MIN) temp = FIONA_COOLANT_TEMP_MIN;
    if (temp > FIONA_COOLANT_TEMP_MAX) temp = FIONA_COOLANT_TEMP_MAX;
    cur_temp = temp;
    update_coolant_temp_indicator();
}
void fiona_set_fan_speed(uint8_t speed) { cur_fan = speed; update_fan_speed_indicator(); }

/* ---- Индикатор передачи АКПП ----
 * Четыре диагонали вокруг шкалы топлива, слева направо: 1-я...4-я.
 * Цвет — цвет тахометра (передаёт hud_view). Неясная передача
 * (confidence < 60) — 50% яркости, N/P или нет передачи — погашены. */
void fiona_set_gear(uint8_t gear, uint8_t confidence, uint32_t color)
{
    lv_color_t c = lv_color_hex(color);
    bool lit = (gear >= 1 && gear <= 4);
    bool certain = (confidence >= 60);

    for (int i = 0; i < 4; i++) {
        lv_obj_t *ln = gear_lines[i];
        if (!ln) continue;
        if (lit && i < gear) {
            lv_obj_set_style_line_color(ln, c, LV_PART_MAIN);
            lv_obj_set_style_line_opa(ln, certain ? LV_OPA_COVER : LV_OPA_50, LV_PART_MAIN);
        } else {
            lv_obj_set_style_line_opa(ln, LV_OPA_0, LV_PART_MAIN);
        }
    }
}

/* ---- Индикатор усталости (справа, зеркально ОЖ) ----
 * Шкала: ratio = накопленные часы / порог DEMAND текущих условий.
 * Подпись: время поездки H:MM. show=false — мигание на DEMAND. */
void fiona_set_fatigue(float ratio, uint32_t color, uint32_t trip_sec, bool show)
{
    lv_color_t c = lv_color_hex(color);
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;

    if (ind_fan_speed_line) {
        float start_x = IND_FAN_SPEED_LEFT_X, start_y = IND_FAN_SPEED_Y_LEFT;
        float end_x = IND_FAN_SPEED_LEFT_X +
                      (IND_FAN_SPEED_RIGHT_X - IND_FAN_SPEED_LEFT_X) * ratio;
        float end_y = IND_FAN_SPEED_Y_LEFT +
                      (IND_FAN_SPEED_Y_RIGHT - IND_FAN_SPEED_Y_LEFT) * ratio;
        update_indicator_line(ind_fan_speed_line, start_x, start_y,
                              end_x, end_y, (float)LINE_W_INDICATOR_BRIGHT);
        lv_obj_set_style_line_color(ind_fan_speed_line, c, LV_PART_MAIN);
        lv_obj_set_style_line_opa(ind_fan_speed_line,
                                  show ? LV_OPA_COVER : LV_OPA_0, LV_PART_MAIN);
    }

    if (ui_LabelVentPWM) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%lu:%02lu",
                 (unsigned long)(trip_sec / 3600),
                 (unsigned long)((trip_sec / 60) % 60));
        lv_label_set_text(ui_LabelVentPWM, buf);
        lv_obj_set_style_text_color(ui_LabelVentPWM, c, LV_PART_MAIN);
        lv_obj_set_style_text_opa(ui_LabelVentPWM, show ? 255 : 0, LV_PART_MAIN);
    }
}
void fiona_set_instant_fuel(uint8_t rate) { if (rate > FIONA_INST_FUEL_MAX) rate = FIONA_INST_FUEL_MAX; cur_fuel_rate = rate; update_instant_fuel_indicator(); }

void fiona_set_fuel_level(uint16_t level_liters) {
    cur_fuel_level = level_liters * 10;
    if (cur_fuel_level > FIONA_FUEL_LEVEL_MAX) cur_fuel_level = FIONA_FUEL_LEVEL_MAX;
    update_fuel_gauge();
}

void fiona_set_speed_shadow_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    for (int i = 0; i < 4; i++) if (speed_shadow_lines[i]) lv_obj_set_style_line_color(speed_shadow_lines[i], c, LV_PART_MAIN);
}
void fiona_set_tach_shadow_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    for (int i = 0; i < 4; i++) if (tach_shadow_lines[i]) lv_obj_set_style_line_color(tach_shadow_lines[i], c, LV_PART_MAIN);
}

void fiona_set_event_indicators(bool on) {
    if (event_indicator_speed) {
        if (on) { lv_obj_remove_style(event_indicator_speed, &style_contour_dim, LV_PART_MAIN); lv_obj_add_style(event_indicator_speed, &style_contour, LV_PART_MAIN); }
        else   { lv_obj_remove_style(event_indicator_speed, &style_contour, LV_PART_MAIN); lv_obj_add_style(event_indicator_speed, &style_contour_dim, LV_PART_MAIN); }
    }
    if (event_indicator_tach) {
        if (on) { lv_obj_remove_style(event_indicator_tach, &style_contour_dim, LV_PART_MAIN); lv_obj_add_style(event_indicator_tach, &style_contour, LV_PART_MAIN); }
        else   { lv_obj_remove_style(event_indicator_tach, &style_contour, LV_PART_MAIN); lv_obj_add_style(event_indicator_tach, &style_contour_dim, LV_PART_MAIN); }
    }
}

// ========== ФУНКЦИИ ТЕКСТОВЫХ МЕТОК ==========
void fiona_set_time_digit(const char * time_str) {
    if (ui_LabelTime) lv_label_set_text(ui_LabelTime, time_str);
}

void fiona_set_instant_fuel_text(uint8_t rate_lh, uint8_t rate_l100) {
    if (ui_LabelRashod) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.1f л/ч %u л/100", rate_lh / 10.0f, rate_l100);
        lv_label_set_text(ui_LabelRashod, buf);
    }
}

void fiona_set_status_down(const char * text) {
    if (ui_LabelDashStatusDown) lv_label_set_text(ui_LabelDashStatusDown, text);
}

void fiona_set_odo_text(const char * text) {
    if (ui_LabelOdo) lv_label_set_text(ui_LabelOdo, text);
}

void fiona_set_day_odo_text(const char * text) {
    if (ui_LabelDeyOdo) lv_label_set_text(ui_LabelDeyOdo, text);
}

void fiona_set_info_left(const char * text) {
    fiona_set_info_left_line(0, text);
}

void fiona_set_info_left_line(int idx, const char *text) {
    if (idx < 0 || idx >= FIONA_INFO_LINES) return;
    if (ui_InfoLeft[idx]) lv_label_set_text(ui_InfoLeft[idx], text ? text : "");
}

void fiona_set_info_right(const char * text) {
    fiona_set_info_right_line(0, text);
}

void fiona_set_info_right_line(int idx, const char *text) {
    if (idx < 0 || idx >= FIONA_INFO_LINES) return;
    if (ui_InfoRight[idx]) lv_label_set_text(ui_InfoRight[idx], text ? text : "");
}

// ========== ФУНКЦИИ УПРАВЛЕНИЯ ИЗОБРАЖЕНИЯМИ ==========
void fiona_set_image_speed(bool visible) {
    if (ui_ImageSpeed) {
        if (visible) lv_obj_remove_flag(ui_ImageSpeed, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ui_ImageSpeed, LV_OBJ_FLAG_HIDDEN);
    }
}

void fiona_set_image_wifi(bool active) {
    if (ui_ImageWiFi) {
        lv_obj_set_style_image_opa(ui_ImageWiFi, active ? 255 : 128, LV_PART_MAIN);
    }
}

void fiona_set_image_gps(bool active) {
    if (ui_ImageGPS) {
        lv_obj_set_style_image_opa(ui_ImageGPS, active ? 255 : 128, LV_PART_MAIN);
    }
}

void fiona_set_image_server(bool active) {
    if (ui_ImageServerOn) {
        lv_obj_set_style_image_opa(ui_ImageServerOn, active ? 255 : 128, LV_PART_MAIN);
    }
}

void fiona_set_image_cat(bool visible) {
    if (ui_ImageCat) {
        if (visible) lv_obj_remove_flag(ui_ImageCat, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ui_ImageCat, LV_OBJ_FLAG_HIDDEN);
    }
}

void fiona_set_image_esp(bool visible) {
    if (ui_ImageESPConnect) {
        if (visible) lv_obj_remove_flag(ui_ImageESPConnect, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ui_ImageESPConnect, LV_OBJ_FLAG_HIDDEN);
    }
}

// ========== ФУНКЦИИ ДИНАМИЧЕСКОГО УПРАВЛЕНИЯ ЦВЕТОМ ==========
void fiona_set_speed_digit_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    if (ui_LabelSpeedDigit) {
        lv_obj_set_style_text_color(ui_LabelSpeedDigit, c, LV_PART_MAIN);
    }
    if (speed_beacon) {
        lv_led_set_color(speed_beacon, c);
        lv_obj_set_style_shadow_color(speed_beacon, c, LV_PART_MAIN);
    }
    for (int i = 0; i < 14; i++) {
        if (fly_diodes[i].obj) {
            lv_led_set_color(fly_diodes[i].obj, c);
            lv_obj_set_style_shadow_color(fly_diodes[i].obj, c, LV_PART_MAIN);
        }
    }
}

void fiona_set_rpm_digit_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    if (ui_LabelTaho) {
        lv_obj_set_style_text_color(ui_LabelTaho, c, LV_PART_MAIN);
    }
    if (rpm_beacon) {
        lv_led_set_color(rpm_beacon, c);
        lv_obj_set_style_shadow_color(rpm_beacon, c, LV_PART_MAIN);
    }
    for (int i = 14; i < 28; i++) {
        if (fly_diodes[i].obj) {
            lv_led_set_color(fly_diodes[i].obj, c);
            lv_obj_set_style_shadow_color(fly_diodes[i].obj, c, LV_PART_MAIN);
        }
    }
}

void fiona_set_time_color(uint32_t color) {
    if (ui_LabelTime) lv_obj_set_style_text_color(ui_LabelTime, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_coolant_temp_digit_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    if (ui_LabelTempNum) lv_obj_set_style_text_color(ui_LabelTempNum, c, LV_PART_MAIN);
    if (ind_coolant_temp_line) lv_obj_set_style_line_color(ind_coolant_temp_line, c, LV_PART_MAIN);
}

void fiona_set_fan_digit_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    if (ui_LabelVentPWM) lv_obj_set_style_text_color(ui_LabelVentPWM, c, LV_PART_MAIN);
    if (ind_fan_speed_line) lv_obj_set_style_line_color(ind_fan_speed_line, c, LV_PART_MAIN);
}

void fiona_set_instant_fuel_digit_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    if (ui_LabelRashod) lv_obj_set_style_text_color(ui_LabelRashod, c, LV_PART_MAIN);
    if (ind_inst_fuel_line_left) lv_obj_set_style_line_color(ind_inst_fuel_line_left, c, LV_PART_MAIN);
    if (ind_inst_fuel_line_right) lv_obj_set_style_line_color(ind_inst_fuel_line_right, c, LV_PART_MAIN);
}

void fiona_set_info_left_color(uint32_t color) {
    if (ui_LabelInfoLeft) lv_obj_set_style_text_color(ui_LabelInfoLeft, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_info_right_color(uint32_t color) {
    if (ui_LabelInfoRight) lv_obj_set_style_text_color(ui_LabelInfoRight, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_odo_color(uint32_t color) {
    if (ui_LabelOdo) lv_obj_set_style_text_color(ui_LabelOdo, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_day_odo_color(uint32_t color) {
    if (ui_LabelDeyOdo) lv_obj_set_style_text_color(ui_LabelDeyOdo, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_status_down_color(uint32_t color) {
    if (ui_LabelDashStatusDown) lv_obj_set_style_text_color(ui_LabelDashStatusDown, lv_color_hex(color), LV_PART_MAIN);
}

void fiona_set_speed_ticks_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    for (int i = 0; i < num_speed_ticks; i++) {
        if (speed_ticks[i].line) {
            lv_obj_set_style_line_color(speed_ticks[i].line, c, LV_PART_MAIN);
        }
        if (speed_ticks[i].label && *(speed_ticks[i].label)) {
            lv_obj_set_style_text_color(*(speed_ticks[i].label), c, LV_PART_MAIN);
        }
    }
}

void fiona_set_rpm_ticks_color(uint32_t color) {
    lv_color_t c = lv_color_hex(color);
    for (int i = 0; i < num_rpm_ticks; i++) {
        if (rpm_ticks[i].line) {
            lv_obj_set_style_line_color(rpm_ticks[i].line, c, LV_PART_MAIN);
        }
        if (rpm_ticks[i].label && *(rpm_ticks[i].label)) {
            lv_obj_set_style_text_color(*(rpm_ticks[i].label), c, LV_PART_MAIN);
        }
    }
}

// ========== ЗАГЛУШКИ ДЛЯ СОВМЕСТИМОСТИ ==========
void fiona_set_speed_digit(uint8_t speed) {}
void fiona_set_rpm_digit(uint16_t rpm) {}
void fiona_set_coolant_temp_digit(int16_t temp) {}
void fiona_set_fan_digit(uint8_t speed) {}
void fiona_set_instant_fuel_digit(uint8_t rate_lh, uint8_t rate_l100) {}
void fiona_set_fuel_digit(uint8_t level) {}
void fiona_set_odo(uint32_t odo) {}
void fiona_set_day_odo(uint16_t day_odo) {}

// ========== ОБРАБОТЧИКИ КЛИКОВ ==========
static gui_void_cb_t s_refuel_cb = NULL;

void gui_set_refuel_cb(gui_void_cb_t cb)
{
    s_refuel_cb = cb;
}

static void ui_event_ContainerReFuel(lv_event_t * e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED && s_refuel_cb) {
        s_refuel_cb();
    }
}

static void ui_event_ContainerClimat(lv_event_t * e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        /* климат: позже */
    }
}

static void ui_event_wifi_click(lv_event_t * e) {
    /* wifi toggle: позже */
}

static gui_void_cb_t s_server_cb = NULL;

void gui_set_server_cb(gui_void_cb_t cb)
{
    s_server_cb = cb;
}

static void ui_event_server_click(lv_event_t * e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED && s_server_cb) {
        s_server_cb();
    }
}

// ============ ИНИЦИАЛИЗАЦИЯ ЭКРАНА ============
void ui_mainScreen_screen_init(void) {
    init_styles();
    ui_mainScreen = lv_obj_create(NULL);
    lv_obj_remove_flag(ui_mainScreen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_mainScreen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_mainScreen, 255, LV_PART_MAIN);

    // летающие диоды
    for (int i = 0; i < FLY_DIODES_COUNT; i++) {
        fly_diodes[i].obj = create_diode(ui_mainScreen, FLY_DIODE_SIZE, lv_color_hex(COLOR_TICK_LONG), FLY_AURA_MAX);
        fly_diodes[i].start.x = (int)fly_trajectories[i].start_x;
        fly_diodes[i].start.y = (int)fly_trajectories[i].start_y;
        fly_diodes[i].finish.x = (int)fly_trajectories[i].finish_x;
        fly_diodes[i].finish.y = (int)fly_trajectories[i].finish_y;
        fly_diodes[i].reverse_anim = false;
        move_diode(fly_diodes[i].obj, fly_diodes[i].start.x, fly_diodes[i].start.y);
        lv_obj_add_flag(fly_diodes[i].obj, LV_OBJ_FLAG_HIDDEN);
    }

    // Метка температуры
    ui_LabelTempNum = lv_label_create(ui_mainScreen);
    lv_obj_set_x(ui_LabelTempNum, 140);
    lv_obj_set_y(ui_LabelTempNum, 50);
    lv_label_set_text(ui_LabelTempNum, "t-000°С");
    lv_obj_remove_flag(ui_LabelTempNum,
                       LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE |
                       LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelTempNum, lv_color_hex(COLOR_INDICATOR), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelTempNum, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelTempNum, &ui_font_BaseFont, LV_PART_MAIN);

    // Метка оборотов вентилятора
    ui_LabelVentPWM = lv_label_create(ui_mainScreen);
    lv_obj_set_align(ui_LabelVentPWM, LV_ALIGN_CENTER);
    lv_obj_set_x(ui_LabelVentPWM, 328);
    lv_obj_set_y(ui_LabelVentPWM, -242);
    lv_label_set_text(ui_LabelVentPWM, "0");
    lv_obj_remove_flag(ui_LabelVentPWM,
                       LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE |
                       LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelVentPWM, lv_color_hex(COLOR_INDICATOR), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelVentPWM, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelVentPWM, &ui_font_BaseFont, LV_PART_MAIN);

    // теневые линии
    speed_shadow_lines[0] = create_line(ui_mainScreen, 0.0f,393.0f, 53.0f,493.0f, &style_shadow);
    speed_shadow_lines[1] = create_line(ui_mainScreen, 53.0f,493.0f, 120.0f,543.0f, &style_shadow);
    speed_shadow_lines[2] = create_line(ui_mainScreen, 434.0f,543.0f, 120.0f,543.0f, &style_shadow);
    speed_shadow_lines[3] = create_line(ui_mainScreen, 434.0f,543.0f, 483.0f,444.0f, &style_shadow);
    tach_shadow_lines[0] = create_line(ui_mainScreen, 1024.0f,393.0f, 971.0f,493.0f, &style_shadow);
    tach_shadow_lines[1] = create_line(ui_mainScreen, 971.0f,493.0f, 904.0f,543.0f, &style_shadow);
    tach_shadow_lines[2] = create_line(ui_mainScreen, 590.0f,543.0f, 904.0f,543.0f, &style_shadow);
    tach_shadow_lines[3] = create_line(ui_mainScreen, 590.0f,543.0f, 541.0f,444.0f, &style_shadow);

    // старые массивы для координат вешек
    const uint8_t speed_values_old[27] = {
        0,20,40,60,80,100,120, 10,30,50,70,90,110,130,
        5,15,25,35,45,55,65,75,85,95,105,115,125
    };
    const uint16_t rpm_values_old[27] = {
        0,1000,2000,3000,4000,5000,6000, 500,1500,2500,3500,4500,5500,6500,
        250,750,1250,1750,2250,2750,3250,3750,4250,4750,5250,5750,6250
    };
    const float tick_coords_speed_old[27][4] = {
        {422.0f,475.0f,395.53f,513.0f},{363.0f,475.0f,328.45f,513.0f},{295.0f,475.0f,247.73f,513.0f},
        {188.75f,462.0f,118.06f,501.87f},{131.5f,418.0f,62.63f,444.68f},{92.0f,368.25f,29.81f,384.58f},
        {62.0f,339.75f,10.47f,349.17f},{384.0f,485.0f,359.65f,513.0f},{319.0f,485.0f,288.57f,513.0f},
        {227.0f,485.0f,186.01f,513.0f},{140.0f,448.0f,82.05f,474.83f},{96.25f,399.25f,46.65f,415.42f},
        {65.25f,355.5f,19.79f,366.24f},{41.25f,323.75f,0.32f,330.58f},{392.0f,495.0f,376.77f,513.0f},
        {361.0f,495.0f,344.38f,513.0f},{327.0f,495.0f,307.59f,513.0f},{290.0f,495.0f,269.23f,513.0f},
        {242.0f,495.0f,218.46f,513.0f},{176.0f,495.0f,146.93f,513.0f},{134.0f,471.5f,100.25f,488.5f},
        {108.0f,444.25f,71.11f,460.21f},{89.5f,417.0f,54.71f,430.19f},{71.5f,389.5f,37.89f,399.38f},
        {55.25f,367.0f,24.41f,374.70f},{45.75f,350.5f,14.90f,357.28f},{33.5f,335.0f,5.79f,340.60f}
    };
    const float tick_coords_rpm_old[27][4] = {
        {602.0f,475.0f,628.47f,513.0f},{661.0f,475.0f,695.55f,513.0f},{729.0f,475.0f,776.27f,513.0f},
        {835.25f,462.0f,905.94f,501.87f},{892.5f,418.0f,961.37f,444.68f},{932.0f,368.25f,994.19f,384.58f},
        {962.0f,339.75f,1013.53f,349.17f},{640.0f,485.0f,664.35f,513.0f},{705.0f,485.0f,735.43f,513.0f},
        {797.0f,485.0f,837.99f,513.0f},{884.0f,448.0f,941.95f,474.83f},{927.75f,399.25f,977.35f,415.42f},
        {958.75f,355.5f,1004.21f,366.24f},{982.75f,323.75f,1023.68f,330.58f},{632.0f,495.0f,647.23f,513.0f},
        {663.0f,495.0f,679.62f,513.0f},{697.0f,495.0f,716.41f,513.0f},{734.0f,495.0f,754.77f,513.0f},
        {782.0f,495.0f,805.54f,513.0f},{848.0f,495.0f,877.07f,513.0f},{890.0f,471.5f,923.75f,488.5f},
        {916.0f,444.25f,952.89f,460.21f},{934.5f,417.0f,969.29f,430.19f},{952.5f,389.5f,986.11f,399.38f},
        {968.75f,367.0f,999.59f,374.70f},{978.25f,350.5f,1009.10f,357.28f},{990.5f,335.0f,1018.21f,340.60f}
    };

    // отсортированные вешки
    const uint8_t speed_values_sorted[14] = {0,10,20,30,40,50,60,70,80,90,100,110,120,130};
    const uint16_t rpm_values_sorted[14] = {0,500,1000,1500,2000,2500,3000,3500,4000,4500,5000,5500,6000,6500};
    const int8_t fly_diode_map_sorted[14] = {0,7,1,8,2,9,3,10,4,11,5,12,6,13};

    for (int i = 0; i < 14; i++) {
        int old_idx = -1;
        for (int j = 0; j < 27; j++) if (speed_values_old[j] == speed_values_sorted[i]) { old_idx = j; break; }
        bool is_long = (old_idx < 7);
        lv_obj_t *line = create_line(ui_mainScreen, tick_coords_speed_old[old_idx][0], tick_coords_speed_old[old_idx][1],
                                     tick_coords_speed_old[old_idx][2], tick_coords_speed_old[old_idx][3],
                                     is_long ? &style_tick_long_dim : &style_tick_medium_dim);
        int8_t fly_idx = fly_diode_map_sorted[i];
        lv_obj_t **lab = is_long ? &labels[i/2] : NULL;
        speed_ticks[num_speed_ticks++] = (tick_info_t){line, speed_values_sorted[i], fly_idx, fly_idx, lab};
    }
    const uint8_t short_speed[13] = {5,15,25,35,45,55,65,75,85,95,105,115,125};
    for (int i = 0; i < 13; i++) {
        int old_idx = -1;
        for (int j = 0; j < 27; j++) if (speed_values_old[j] == short_speed[i]) { old_idx = j; break; }
        lv_obj_t *line = create_line(ui_mainScreen, tick_coords_speed_old[old_idx][0], tick_coords_speed_old[old_idx][1],
                                     tick_coords_speed_old[old_idx][2], tick_coords_speed_old[old_idx][3], &style_tick_short_dim);
        speed_ticks[num_speed_ticks++] = (tick_info_t){line, short_speed[i], -1, -1, NULL};
    }
    for (int i = 0; i < 14; i++) {
        int old_idx = -1;
        for (int j = 0; j < 27; j++) if (rpm_values_old[j] == rpm_values_sorted[i]) { old_idx = j; break; }
        bool is_long = (old_idx < 7);
        lv_obj_t *line = create_line(ui_mainScreen, tick_coords_rpm_old[old_idx][0], tick_coords_rpm_old[old_idx][1],
                                     tick_coords_rpm_old[old_idx][2], tick_coords_rpm_old[old_idx][3],
                                     is_long ? &style_tick_long_dim : &style_tick_medium_dim);
        int8_t fly_idx = fly_diode_map_sorted[i] + 14;
        lv_obj_t **lab = is_long ? &labels[7 + i/2] : NULL;
        rpm_ticks[num_rpm_ticks++] = (tick_info_t){line, rpm_values_sorted[i], fly_idx, fly_idx, lab};
    }
    const uint16_t short_rpm[13] = {250,750,1250,1750,2250,2750,3250,3750,4250,4750,5250,5750,6250};
    for (int i = 0; i < 13; i++) {
        int old_idx = -1;
        for (int j = 0; j < 27; j++) if (rpm_values_old[j] == short_rpm[i]) { old_idx = j; break; }
        lv_obj_t *line = create_line(ui_mainScreen, tick_coords_rpm_old[old_idx][0], tick_coords_rpm_old[old_idx][1],
                                     tick_coords_rpm_old[old_idx][2], tick_coords_rpm_old[old_idx][3], &style_tick_short_dim);
        rpm_ticks[num_rpm_ticks++] = (tick_info_t){line, short_rpm[i], -1, -1, NULL};
    }

    create_line(ui_mainScreen, 90.97f,48.49f, 266.15f,24.23f, &style_indicator_dim);
    create_line(ui_mainScreen, 757.85f,24.23f, 933.03f,48.49f, &style_indicator_dim);
    create_line(ui_mainScreen, 338.0f,57.0f, 686.0f,57.0f, &style_indicator_dim);

    create_line(ui_mainScreen, 0.0f,330.0f, 77.0f,471.0f, &style_contour_dim);
    create_line(ui_mainScreen, 77.0f,471.0f, 133.25f,513.25f, &style_contour_dim);
    create_line(ui_mainScreen, 416.0f,513.0f, 133.0f,513.0f, &style_contour_dim);
    create_line(ui_mainScreen, 1024.0f,330.0f, 947.0f,471.0f, &style_contour_dim);
    create_line(ui_mainScreen, 947.0f,471.0f, 890.75f,513.25f, &style_contour_dim);
    create_line(ui_mainScreen, 608.0f,513.0f, 891.0f,513.0f, &style_contour_dim);
    event_indicator_speed = create_line(ui_mainScreen, 496.0f,391.0f, 416.0f,513.0f, &style_contour_dim);
    event_indicator_tach  = create_line(ui_mainScreen, 528.0f,391.0f, 608.0f,513.0f, &style_contour_dim);

    gear_lines[0] = speed_shadow_lines[3];
    gear_lines[1] = event_indicator_speed;
    gear_lines[2] = event_indicator_tach;
    gear_lines[3] = tach_shadow_lines[3];

    create_line(ui_mainScreen, 29.25f,67.25f, 79.0f,35.25f, &style_top);
    create_line(ui_mainScreen, 79.0f,35.0f, 274.0f,8.0f, &style_top);
    create_line(ui_mainScreen, 274.0f,8.0f, 328.0f,42.0f, &style_top);
    create_line(ui_mainScreen, 328.0f,42.0f, 696.0f,42.0f, &style_top);
    create_line(ui_mainScreen, 696.0f,42.0f, 750.0f,8.0f, &style_top);
    create_line(ui_mainScreen, 750.0f,8.0f, 945.0f,35.0f, &style_top);
    create_line(ui_mainScreen, 945.0f,35.0f, 995.0f,67.0f, &style_top);

    for (int i = 0; i < LABEL_COUNT; i++) {
        labels[i] = lv_label_create(ui_mainScreen);
        lv_label_set_text(labels[i], label_data[i].text);
        lv_obj_set_style_text_color(labels[i], lv_color_darken(lv_color_hex(COLOR_TICK_LONG), DIM_FACTOR), LV_PART_MAIN);
        lv_obj_set_style_text_font(labels[i], &ui_font_BaseFont, LV_PART_MAIN);
        lv_obj_update_layout(labels[i]);
        lv_obj_set_pos(labels[i], label_data[i].x - lv_obj_get_width(labels[i])/2, label_data[i].y - lv_obj_get_height(labels[i])/2);
    }

    speed_beacon = create_diode(ui_mainScreen, BEACON_SIZE, lv_color_hex(COLOR_TICK_LONG), BEACON_AURA);
    rpm_beacon   = create_diode(ui_mainScreen, BEACON_SIZE, lv_color_hex(COLOR_TICK_LONG), BEACON_AURA);

    ind_coolant_temp_line = create_line(ui_mainScreen, IND_COOLANT_TEMP_RIGHT_X, IND_COOLANT_TEMP_Y_RIGHT,
                                        IND_COOLANT_TEMP_RIGHT_X, IND_COOLANT_TEMP_Y_RIGHT, &style_indicator_bright);
    ind_fan_speed_line = create_line(ui_mainScreen, IND_FAN_SPEED_LEFT_X, IND_FAN_SPEED_Y_LEFT,
                                     IND_FAN_SPEED_LEFT_X, IND_FAN_SPEED_Y_LEFT, &style_indicator_bright);
    float center_x = (IND_INST_FUEL_LEFT_X + IND_INST_FUEL_RIGHT_X)/2.0f;
    ind_inst_fuel_line_left  = create_line(ui_mainScreen, center_x, IND_INST_FUEL_Y, center_x, IND_INST_FUEL_Y, &style_indicator_bright);
    ind_inst_fuel_line_right = create_line(ui_mainScreen, center_x, IND_INST_FUEL_Y, center_x, IND_INST_FUEL_Y, &style_indicator_bright);
    for (int i = 0; i < FUEL_SEGMENTS_COUNT; i++) fuel_lines[i] = create_line(ui_mainScreen, 0,0,0,0, &style_fuel);

    dyn_speed_segments[0] = create_line(ui_mainScreen, 416,513, 416,513, &style_contour);
    dyn_speed_segments[1] = create_line(ui_mainScreen, 133.25,513.25, 133.25,513.25, &style_contour);
    dyn_speed_segments[2] = create_line(ui_mainScreen, 77,471, 77,471, &style_contour);
    dyn_rpm_segments[0] = create_line(ui_mainScreen, 608,513, 608,513, &style_contour);
    dyn_rpm_segments[1] = create_line(ui_mainScreen, 890.75,513.25, 890.75,513.25, &style_contour);
    dyn_rpm_segments[2] = create_line(ui_mainScreen, 947,471, 947,471, &style_contour);

    // Метка топлива
    ui_LabelFuel = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelFuel, 495, 350);
    lv_label_set_text(ui_LabelFuel, "55");
    lv_obj_add_flag(ui_LabelFuel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_remove_flag(ui_LabelFuel, LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelFuel, lv_color_hex(0x00FF00), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelFuel, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelFuel, &ui_font_BaseFont, LV_PART_MAIN);

    // Цифровая метка скорости
    ui_LabelSpeedDigit = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelSpeedDigit, 210, 310);
    lv_label_set_text(ui_LabelSpeedDigit, "000");
    lv_obj_remove_flag(ui_LabelSpeedDigit,
                       LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SNAPPABLE |
                       LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM |
                       LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_style_text_color(ui_LabelSpeedDigit, lv_color_hex(COLOR_TICK_LONG), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelSpeedDigit, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelSpeedDigit, &ui_font_Digital, LV_PART_MAIN);

    // Метка тахометра
    ui_LabelTaho = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelTaho, 660, 320);
    lv_label_set_text(ui_LabelTaho, "0");
    lv_obj_add_flag(ui_LabelTaho, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_remove_flag(ui_LabelTaho, LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelTaho, lv_color_hex(COLOR_TICK_LONG), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelTaho, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelTaho, &ui_font_SSaverFont, LV_PART_MAIN);

    // Метка часов: вся ширина экрана, текст по центру. Так строка
    // "00:00:00" и "ДД:ММ:ГГ-ЧЧ:ММ:СС" центрируются одинаково — короткая
    // и длинная не «уезжают» вправо.
    ui_LabelTime = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelTime, 0, 5);
    lv_obj_set_width(ui_LabelTime, 1024);
    lv_label_set_text(ui_LabelTime, "00:00:00");
    lv_obj_set_style_text_align(ui_LabelTime, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_remove_flag(ui_LabelTime,
                       LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE |
                       LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelTime, lv_color_hex(COLOR_TICK_LONG), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelTime, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelTime, &ui_font_BaseFont, LV_PART_MAIN);

    // Метка расхода (Rashod)
    ui_LabelRashod = lv_label_create(ui_mainScreen);
    lv_obj_set_x(ui_LabelRashod, 390);
    lv_obj_set_y(ui_LabelRashod, 65);
    lv_label_set_text(ui_LabelRashod, "0.0 л/ч 0 л/100");
    lv_obj_remove_flag(ui_LabelRashod,
                       LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE |
                       LV_OBJ_FLAG_SNAPPABLE);
    lv_obj_set_style_text_color(ui_LabelRashod, lv_color_hex(COLOR_INDICATOR), LV_PART_MAIN);
    lv_obj_set_style_text_opa(ui_LabelRashod, 255, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelRashod, &ui_font_BaseFont, LV_PART_MAIN);

    // Бегущая строка внизу
    ui_LabelDashStatusDown = lv_label_create(ui_mainScreen);
    lv_obj_set_align(ui_LabelDashStatusDown, LV_ALIGN_BOTTOM_MID);
    lv_obj_set_width(ui_LabelDashStatusDown, 1024);
    lv_label_set_long_mode(ui_LabelDashStatusDown, LV_LABEL_LONG_SCROLL);
    lv_label_set_text(ui_LabelDashStatusDown, " ");
    lv_obj_set_style_text_color(ui_LabelDashStatusDown, lv_color_hex(0xFFFF00), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui_LabelDashStatusDown, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_LabelDashStatusDown, 128, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelDashStatusDown, &ui_font_BaseFont20, LV_PART_MAIN);

    // Одометр (пробег)
    ui_LabelOdo = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelOdo, 190, 545);
    lv_label_set_text(ui_LabelOdo, "0 км");
    lv_obj_set_style_text_color(ui_LabelOdo, lv_color_hex(0x2196F3), LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelOdo, &ui_font_BaseFont, LV_PART_MAIN);

    // Суточный пробег
    ui_LabelDeyOdo = lv_label_create(ui_mainScreen);
    lv_obj_set_pos(ui_LabelDeyOdo, 740, 545);
    lv_label_set_text(ui_LabelDeyOdo, "0 км");
    lv_obj_set_style_text_color(ui_LabelDeyOdo, lv_color_hex(0x2196F3), LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_LabelDeyOdo, &ui_font_BaseFont, LV_PART_MAIN);

    // Информационный блок слева: 9 строк, каждому значению своя.
    for (int i = 0; i < FIONA_INFO_LINES; i++) {
        ui_InfoLeft[i] = lv_label_create(ui_mainScreen);
        lv_obj_set_pos(ui_InfoLeft[i], 17, 110 + i * FIONA_INFO_LINE_H);
        lv_obj_set_width(ui_InfoLeft[i], 345);
        lv_label_set_text(ui_InfoLeft[i], "");
        lv_obj_set_style_text_color(ui_InfoLeft[i], lv_color_hex(0x2196F3), LV_PART_MAIN);
        lv_obj_set_style_text_font(ui_InfoLeft[i], &ui_font_BaseFont20, LV_PART_MAIN);
    }

    // Информационный блок справа: тоже 9 строк.
    for (int i = 0; i < FIONA_INFO_LINES; i++) {
        ui_InfoRight[i] = lv_label_create(ui_mainScreen);
        lv_obj_set_align(ui_InfoRight[i], LV_ALIGN_CENTER);
        lv_obj_set_x(ui_InfoRight[i], 321);
        lv_obj_set_y(ui_InfoRight[i], -100 + i * FIONA_INFO_LINE_H);
        lv_obj_set_width(ui_InfoRight[i], 345);
        lv_label_set_text(ui_InfoRight[i], "");
        lv_obj_set_style_text_color(ui_InfoRight[i], lv_color_hex(0x2196F3), LV_PART_MAIN);
        lv_obj_set_style_text_font(ui_InfoRight[i], &ui_font_BaseFont20, LV_PART_MAIN);
    }

    // Изображение подложки спидометра
    ui_ImageSpeed = lv_image_create(ui_mainScreen);
    lv_image_set_src(ui_ImageSpeed, &ui_img_speed_png);
    lv_obj_set_pos(ui_ImageSpeed, 370, 100);
    lv_obj_add_flag(ui_ImageSpeed, LV_OBJ_FLAG_HIDDEN);

    // WiFi
    ui_ImageWiFi = lv_image_create(ui_mainScreen);
    lv_image_set_src(ui_ImageWiFi, &ui_img_iconwifi_png);
    lv_obj_set_pos(ui_ImageWiFi, 0, 5);
    lv_obj_set_style_image_opa(ui_ImageWiFi, 128, LV_PART_MAIN);
    lv_obj_add_flag(ui_ImageWiFi, LV_OBJ_FLAG_CLICKABLE);
    ui_common_apply_pressed_image(ui_ImageWiFi);
    lv_obj_add_event_cb(ui_ImageWiFi, ui_event_wifi_click, LV_EVENT_CLICKED, NULL);

    // GPS
    ui_ImageGPS = lv_image_create(ui_mainScreen);
    ui_common_apply_pressed_image(ui_ImageGPS);
    lv_image_set_src(ui_ImageGPS, &ui_img_gps_png);
    lv_obj_set_pos(ui_ImageGPS, 970, 5);
    lv_obj_set_style_image_opa(ui_ImageGPS, 128, LV_PART_MAIN);

    // ServerOn
    ui_ImageServerOn = lv_image_create(ui_mainScreen);
    lv_image_set_src(ui_ImageServerOn, &ui_img_serverwifi_png);
    lv_obj_set_pos(ui_ImageServerOn, 930, 500);
    lv_obj_set_style_image_opa(ui_ImageServerOn, 128, LV_PART_MAIN);
    lv_obj_add_flag(ui_ImageServerOn, LV_OBJ_FLAG_CLICKABLE);
    ui_common_apply_pressed_image(ui_ImageServerOn);
    lv_obj_add_event_cb(ui_ImageServerOn, ui_event_server_click, LV_EVENT_CLICKED, NULL);

    // Кот
    ui_ImageCat = lv_image_create(ui_mainScreen);
    lv_image_set_src(ui_ImageCat, &ui_img_red_cat_png);
    lv_obj_set_pos(ui_ImageCat, 450, 260);
    lv_obj_add_flag(ui_ImageCat, LV_OBJ_FLAG_HIDDEN);

    // ESPConnect
    ui_ImageESPConnect = lv_image_create(ui_mainScreen);
    lv_image_set_src(ui_ImageESPConnect, &ui_img_esp_png);
    lv_obj_set_pos(ui_ImageESPConnect, 0, 520);
    lv_obj_add_flag(ui_ImageESPConnect, LV_OBJ_FLAG_HIDDEN);

    /* ---------- Арк громкости (в центре экрана) ---------- */
    ui_ArcVolume = lv_arc_create(ui_mainScreen);
    lv_obj_set_width(ui_ArcVolume, 400);
    lv_obj_set_height(ui_ArcVolume, 400);
    lv_obj_set_align(ui_ArcVolume, LV_ALIGN_CENTER);
    /*lv_obj_remove_flag(ui_ArcVolume,
                       LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_CLICK_FOCUSABLE | 
                       LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SNAPPABLE | LV_OBJ_FLAG_SCROLLABLE | 
                       LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM | LV_OBJ_FLAG_SCROLL_CHAIN);*/
    lv_arc_set_range(ui_ArcVolume, 0, 100);
    lv_arc_set_value(ui_ArcVolume, 60);
    lv_arc_set_bg_angles(ui_ArcVolume, 145, 35);
    lv_obj_set_style_arc_width(ui_ArcVolume, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_flag(ui_ArcVolume, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_opa(ui_ArcVolume, LV_OPA_0, LV_PART_MAIN);
    /* Не перехватывать жесты: арк занимает 400x400 в центре и иначе
     * съедает свайпы навигации. */
    lv_obj_remove_flag(ui_ArcVolume, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(ui_ArcVolume, ui_event_volume_changed, LV_EVENT_VALUE_CHANGED, NULL);

    /* Кот НЕ кликабелен (2026-12-12): клик по нему показывал арк
     * громкости, который занимал 400x400 в центре и перехватывал свайпы
     * навигации. Вызов громкости будет другим способом. */
    lv_obj_remove_flag(ui_ImageCat, LV_OBJ_FLAG_CLICKABLE);

    // Прозрачные клик-зоны
    ui_ContainerReFuel = lv_obj_create(ui_mainScreen);
    lv_obj_remove_style_all(ui_ContainerReFuel);
    lv_obj_set_size(ui_ContainerReFuel, 146, 154);
    lv_obj_set_pos(ui_ContainerReFuel, 440, 390);
    lv_obj_add_flag(ui_ContainerReFuel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui_ContainerReFuel, ui_event_ContainerReFuel, LV_EVENT_ALL, NULL);

    ui_ContainerClimat = lv_obj_create(ui_mainScreen);
    lv_obj_remove_style_all(ui_ContainerClimat);
    lv_obj_set_size(ui_ContainerClimat, 365, 99);
    lv_obj_set_pos(ui_ContainerClimat, 332, 2);
    lv_obj_add_flag(ui_ContainerClimat, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui_ContainerClimat, ui_event_ContainerClimat, LV_EVENT_ALL, NULL);

    speed_seg1_fixed = speed_seg2_fixed = rpm_seg1_fixed = rpm_seg2_fixed = false;
}

void ui_mainScreen_screen_destroy(void) {
    if (ui_mainScreen) lv_obj_del(ui_mainScreen);
    if (hide_timer) lv_timer_del(hide_timer);
    hide_timer = NULL;
    ui_ArcVolume = NULL;
    ui_mainScreen = NULL;
    ui_LabelFuel = NULL;
    ui_LabelSpeedDigit = NULL;
    ui_LabelTaho = NULL;
    ui_LabelTime = NULL;
    ui_LabelRashod = NULL;
    ui_LabelTempNum = NULL;
    ui_LabelVentPWM = NULL;
    ui_LabelDashStatusDown = NULL;
    ui_LabelOdo = NULL;
    ui_LabelDeyOdo = NULL;
    ui_LabelInfoLeft = NULL;
    ui_LabelInfoRight = NULL;
    ui_ImageSpeed = NULL;
    ui_ImageWiFi = NULL;
    ui_ImageGPS = NULL;
    ui_ImageServerOn = NULL;
    ui_ImageCat = NULL;
    ui_ImageESPConnect = NULL;
    ui_ContainerReFuel = NULL;
    ui_ContainerClimat = NULL;
}