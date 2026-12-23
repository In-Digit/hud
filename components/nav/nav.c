/*
 * nav — навигация между экранами и шторками. См. nav.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nav.h"

#include <string.h>

#include "esp_log.h"

#include "ui_mainScreen.h"

static const char *TAG = "NAV";

static void on_gesture(lv_event_t *e);
static void canvas_set_active(bool active);
static const char *dir_name(lv_dir_t d);

/* =========================================================================
 *  РЕЕСТР ЭКРАНОВ
 * =========================================================================
 * Порядок = порядок листания горизонтальным свайпом.
 * Первый — приборка (создаётся отдельно, передаётся в nav_init).
 *
 * ДОБАВИТЬ ЭКРАН: написать фабрику и дописать строку сюда.
 * ======================================================================= */
typedef struct {
    const char          *name;
    nav_screen_create_t  create;   /* NULL = экран передан извне (приборка) */
} nav_screen_def_t;

extern lv_obj_t *settings_screen_create(void);
extern void settings_screen_refresh(void);
extern lv_obj_t *logs_screen_create(void);
extern lv_obj_t *trip_screen_create(void);
extern void trip_screen_update(void);

static const nav_screen_def_t NAV_SCREENS[] = {
    { "ПРИБОРКА",  NULL },                    /* home, передаётся в nav_init */
    { "ПОЕЗДКА",   trip_screen_create },
    { "НАСТРОЙКИ", settings_screen_create },
    { "ЛОГИ",      logs_screen_create    },
};

#define NAV_SCREEN_COUNT  ((int)(sizeof(NAV_SCREENS) / sizeof(NAV_SCREENS[0])))

/* =========================================================================
 *  ШТОРКИ (оверлеи на верхнем слое)
 * ========================================================================= */
extern lv_obj_t *create_media_curtain(void);
extern void media_curtain_show(void);
extern void media_curtain_hide(void);
extern void refuel_panel_raise(void);

typedef struct {
    lv_dir_t                dir;      /* направление свайпа для открытия */
    nav_curtain_create_t    create;
    lv_obj_t               *obj;
} nav_curtain_def_t;

static nav_curtain_def_t NAV_CURTAINS[] = {
    { LV_DIR_TOP,    NULL },                  /* вверх: шторка заправки (своя) */
    { LV_DIR_BOTTOM, create_media_curtain },
};

#define NAV_CURTAIN_COUNT ((int)(sizeof(NAV_CURTAINS) / sizeof(NAV_CURTAINS[0])))

/* ========================================================================= */

static lv_obj_t *s_home       = NULL;
static lv_obj_t *s_screens[NAV_SCREEN_COUNT];
static int       s_current    = 0;
static bool      s_inited     = false;

/* Активная шторка (индекс в NAV_CURTAINS или -1). */
static int       s_curtain    = -1;

/* Шторка заправки живёт в своём компоненте — сообщаем ему через колбэки. */
extern void refuel_panel_show(void);
extern bool refuel_panel_is_visible(void);

/* ------------------------------------------------------------------------- */
/*  Шторки                                                                   */
/* ------------------------------------------------------------------------- */

bool nav_curtain_active(void)
{
    /* ВАЖНО: спрашиваем реальное состояние, а не свой флаг.
     * Шторку заправки закрывает её собственная кнопка (refuel_panel_hide),
     * и nav об этом не узнаёт — флаг s_curtain остался бы выставленным
     * навсегда, блокируя все жесты. */
    if (s_curtain < 0) {
        return false;
    }
    if (NAV_CURTAINS[s_curtain].dir == LV_DIR_TOP) {
        if (!refuel_panel_is_visible()) {
            s_curtain = -1;      /* закрылась сама — синхронизируем */
            return false;
        }
        return true;
    }
    lv_obj_t *o = NAV_CURTAINS[s_curtain].obj;
    if (o != NULL && lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        s_curtain = -1;
        return false;
    }
    return true;
}

void nav_curtain_close(void)
{
    if (s_curtain < 0) {
        return;
    }

    nav_curtain_def_t *c = &NAV_CURTAINS[s_curtain];

    if (c->dir == LV_DIR_TOP) {
        /* Шторка заправки — своя логика скрытия. */
        extern void refuel_panel_hide(void);
        refuel_panel_hide();
    } else {
        media_curtain_hide();
    }

    ESP_LOGI(TAG, "шторка закрыта (%s)", c->dir == LV_DIR_TOP ? "верх" : "низ");
    s_curtain = -1;
}

static void curtain_open(lv_dir_t dir)
{
    ESP_LOGI(TAG, "curtain_open(dir=%s)", dir_name(dir));

    if (nav_curtain_active()) {
        ESP_LOGI(TAG, "уже открыта — пропуск");
        return;
    }

    for (int i = 0; i < NAV_CURTAIN_COUNT; i++) {
        nav_curtain_def_t *c = &NAV_CURTAINS[i];
        if (c->dir != dir) {
            continue;
        }

        if (c->dir == LV_DIR_TOP) {
            /* Шторка заправки — существующая, показываем её. */
            refuel_panel_show();
        } else {
            if (c->obj == NULL && c->create != NULL) {
                c->obj = c->create();
            }
            /* Показ с анимацией: шторка выезжает сверху (свайп вниз),
             * позицию и видимость выставляет сама. */
            media_curtain_show();
        }

        /* Холст НЕ ТРОГАЕМ.
         *
         * Он ребёнок ПРИБОРКИ (ui_mainScreen), а шторки живут на
         * lv_layer_top() — верхний слой всегда выше любого экрана.
         * Значит шторка над холстом по построению, касания её полей
         * доходят, и скрывать холст не нужно.
         *
         * Раньше здесь стояло canvas_set_active(false) — от времён, когда
         * холст был на том же верхнем слое. После переноса холста на
         * приборку это стало ВРЕДНЫМ: шторка закрывается своей кнопкой,
         * nav об этом не узнаёт, холст остаётся скрытым — и свайпы
         * перестают работать навсегда, до перезагрузки. */
        if (c->dir == LV_DIR_TOP) {
            refuel_panel_raise();
        } else if (c->obj != NULL) {
            lv_obj_move_foreground(c->obj);
        }

        s_curtain = i;
        ESP_LOGI(TAG, "шторка открыта (%s)", dir == LV_DIR_TOP ? "верх" : "низ");
        return;
    }
}

/* ------------------------------------------------------------------------- */
/*  Экраны                                                                   */
/* ------------------------------------------------------------------------- */

int nav_count(void)
{
    return NAV_SCREEN_COUNT;
}

const char *nav_name(int index)
{
    if (index < 0 || index >= NAV_SCREEN_COUNT) {
        return "?";
    }
    return NAV_SCREENS[index].name;
}

int nav_current(void)
{
    return s_current;
}

static lv_obj_t *screen_get(int index)
{
    if (index < 0 || index >= NAV_SCREEN_COUNT) {
        return NULL;
    }
    if (index == 0) {
        return s_home;
    }
    if (s_screens[index] == NULL && NAV_SCREENS[index].create != NULL) {
        s_screens[index] = NAV_SCREENS[index].create();
    }
    return s_screens[index];
}

/* Переход с явным направлением анимации.
 *
 * ПОЧЕМУ НЕ ПО СРАВНЕНИЮ ИНДЕКСОВ: при листании по кругу с приборки
 * (индекс 0) свайп вправо даёт индекс 2 — и сравнение «2 > 0» выбирало
 * анимацию ВЛЕВО, хотя палец шёл вправо. Направление должно приходить
 * от жеста, а не вычисляться из номеров. */
static void nav_goto_dir(int index, bool forward)
{
    if (index < 0) index = NAV_SCREEN_COUNT - 1;
    if (index >= NAV_SCREEN_COUNT) index = 0;
    if (index == s_current) {
        return;
    }

    lv_obj_t *target = screen_get(index);
    if (target == NULL) {
        ESP_LOGW(TAG, "экран %d (%s) не создан", index, nav_name(index));
        return;
    }

    /* forward = листаем вперёд (палец влево): новый экран выезжает справа,
     * значит содержимое двигается влево. */
    lv_screen_load_anim_t anim = forward ? LV_SCR_LOAD_ANIM_MOVE_LEFT
                                         : LV_SCR_LOAD_ANIM_MOVE_RIGHT;

    lv_screen_load_anim(target, anim, 250, 0, false);

    /* Холст нужен только на приборке: на других экранах он перекрыл бы
     * их кнопки. Там жесты ловит сам экран (prepare_screen_gestures). */
    canvas_set_active(index == 0);

    /* Экран настроек показывает живое состояние — обновляем при входе. */
    if (index == 1) {
        settings_screen_refresh();
    }

    ESP_LOGI(TAG, "экран %d -> %d (%s) %s", s_current, index, nav_name(index),
             forward ? "вперёд" : "назад");
    s_current = index;
}

void nav_goto(int index)
{
    nav_goto_dir(index, index > s_current);
}

/* ------------------------------------------------------------------------- */
/*  Жесты                                                                    */
/* ------------------------------------------------------------------------- */

/* Имя направления для лога. */
static const char *dir_name(lv_dir_t d)
{
    switch (d) {
    case LV_DIR_LEFT:   return "ВЛЕВО";
    case LV_DIR_RIGHT:  return "ВПРАВО";
    case LV_DIR_TOP:    return "ВВЕРХ";
    case LV_DIR_BOTTOM: return "ВНИЗ";
    default:            return "?";
    }
}

static void on_gesture(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) {
        ESP_LOGW(TAG, "[gesture] событие пришло, но indev == NULL");
        return;
    }
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);

    ESP_LOGI(TAG, "[gesture] ПРИНЯТ: %s (dir=%d) объект=%p экран=%d шторка=%d",
             dir_name(dir), (int)dir, (void *)lv_event_get_target(e),
             s_current, s_curtain);

    /* Шторка открыта: свайпы игнорируем полностью.
     * Закрывается ТОЛЬКО своей кнопкой (ОК/ОТМЕНА) — свайп для закрытия
     * ненадёжен: в машине легко махнуть случайно (согласовано 2026-12-12). */
    if (nav_curtain_active()) {
        ESP_LOGI(TAG, "[gesture] шторка открыта — жест проигнорирован");
        return;
    }

    switch (dir) {
    case LV_DIR_TOP:
        curtain_open(LV_DIR_TOP);       /* вверх -> шторка заправки */
        break;
    case LV_DIR_BOTTOM:
        curtain_open(LV_DIR_BOTTOM);    /* вниз -> детали поездки */
        break;
    case LV_DIR_LEFT:
        nav_goto_dir(s_current + 1, true);    /* палец влево -> вперёд */
        break;
    case LV_DIR_RIGHT:
        nav_goto_dir(s_current - 1, false);   /* палец вправо -> назад */
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */

/* =========================================================================
 *  ХОЛСТ ЖЕСТОВ
 * =========================================================================
 * Прозрачный прямоугольник по центру экрана, чуть меньше его — ловит
 * свайпы. Углы не закрывает, поэтому угловые иконки (Wi-Fi, GPS, сервер,
 * ESP) продолжают работать как кнопки.
 *
 * ПОЧЕМУ ТАК, А НЕ ВСПЛЫТИЕМ:
 * В lv_indev.c (indev_gesture) жест уходит объекту ПОД ПАЛЬЦЕМ, а затем
 * цикл идёт вверх по флагу GESTURE_BUBBLE:
 *
 *     gesture_obj = indev->pointer.act_obj;
 *     while (gesture_obj && has_flag(gesture_obj, GESTURE_BUBBLE))
 *         gesture_obj = parent(gesture_obj);
 *     if (gesture_obj == NULL) return;      // жест выброшен
 *
 * Если флаг стоит на самом экране, цикл доходит до parent(экран)==NULL
 * и жест теряется. Поэтому: один холст БЕЗ флага всплытия, обработчик
 * прямо на нём. Жест приходит ровно один раз и всегда в одно место.
 * ======================================================================= */

/* Отступ холста от краёв: по бокам 150, сверху/снизу 120.
 * Подобрано под позиции иконок (Wi-Fi 0,5; GPS 970,5;
 * сервер 930,500; ESP 0,520). */
#define CANVAS_MARGIN_X  150
#define CANVAS_MARGIN_Y  120

static lv_obj_t *s_canvas = NULL;

static void canvas_create(void)
{
    if (s_canvas != NULL) {
        return;
    }

    /* ВАЖНО: холст — ребёнок ПРИБОРКИ, а не lv_layer_top().
     *
     * Почему: шторки живут на lv_layer_top(). Если холст тоже там, порядок
     * детей в этом слое пересоздаётся при перерисовке, и холст оказывается
     * выше шторки — съедает касания её полей (нельзя выбрать поле ввода).
     * move_foreground() не помогал: порядок сбивался снова.
     *
     * Ребёнок приборки гарантированно НИЖЕ верхнего слоя, значит шторки
     * всегда над холстом. Это и есть нужное поведение по построению,
     * без всяких поднятий и скрытий. */
    s_canvas = lv_obj_create(ui_mainScreen);
    lv_obj_remove_style_all(s_canvas);
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_SCROLLABLE);
    /* НЕ ставим GESTURE_BUBBLE — иначе жест уйдёт на верхний слой. */
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);

    /* Прозрачный: ничего не рисует, но принимает касания. */
    lv_obj_set_style_bg_opa(s_canvas, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_canvas, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_canvas, 0, LV_PART_MAIN);

    /* Размер берём у ДИСПЛЕЯ, а не у активного экрана: в момент
     * инициализации активный экран может быть ещё не разложен и
     * lv_obj_get_width() вернёт 0 (холст получался 0x0). */
    lv_display_t *disp = lv_display_get_default();
    int32_t w = lv_display_get_horizontal_resolution(disp);
    int32_t h = lv_display_get_vertical_resolution(disp);
    if (w <= 0) w = 1024;
    if (h <= 0) h = 600;

    int32_t cw = w - 2 * CANVAS_MARGIN_X;
    int32_t ch = h - 2 * CANVAS_MARGIN_Y;
    if (cw < 100) cw = 100;
    if (ch < 100) ch = 100;

    /* Явные координаты вместо lv_obj_center(): центрирование зависит от
     * размера родителя на момент вызова, а он может быть ещё не разложен. */
    lv_obj_set_size(s_canvas, cw, ch);
    lv_obj_set_pos(s_canvas, (w - cw) / 2, (h - ch) / 2);
    lv_obj_update_layout(s_canvas);

    lv_obj_add_event_cb(s_canvas, on_gesture, LV_EVENT_GESTURE, NULL);

    ESP_LOGI(TAG, "холст: дисплей=%ldx%ld, объект=%ldx%ld, layer_top=%ldx%ld",
             (long)w, (long)h,
             (long)lv_obj_get_width(s_canvas), (long)lv_obj_get_height(s_canvas),
             (long)lv_obj_get_width(lv_layer_top()),
             (long)lv_obj_get_height(lv_layer_top()));
}

/* Подготовить экран к свайпам БЕЗ холста.
 *
 * Нужно для экранов с активными элементами (настройки, логи): холст на
 * верхнем слое перекрыл бы их кнопки. Здесь наоборот — флаг всплытия
 * ставим на ДОЧЕРНИЕ объекты, а обработчик вешаем на сам экран.
 *
 * КЛЮЧЕВОЙ МОМЕНТ: на самом экране флаг НЕ ставим! Иначе цикл в
 * indev_gesture дойдёт до parent(экран) == NULL и жест выбросится.
 * С флагом только на детях: ребёнок -> parent(экран, без флага) ->
 * цикл останавливается -> событие уходит на экран. */
static void add_gestures_recursive(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);

    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        add_gestures_recursive(lv_obj_get_child(obj, (int32_t)i));
    }
}

static void prepare_screen_gestures(lv_obj_t *scr)
{
    if (scr == NULL) {
        return;
    }

    /* Корень — без флага всплытия, обработчик прямо на нём. */
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr, on_gesture, LV_EVENT_GESTURE, NULL);

    /* Дети — с флагом, чтобы жест всплывал до экрана. */
    uint32_t n = lv_obj_get_child_count(scr);
    for (uint32_t i = 0; i < n; i++) {
        add_gestures_recursive(lv_obj_get_child(scr, (int32_t)i));
    }
}

/* Показать/скрыть холст: пока шторка открыта, он не нужен и мешает
 * нажимать её кнопки. */
/* Холст НИКОГДА не скрываем.
 *
 * Раньше при открытии шторки он прятался, а когда шторка закрывалась
 * своей кнопкой (nav об этом не знает), холст оставался скрытым. Касания
 * проваливались на приборку под ним — и зона топлива ловила их как КЛИК,
 * открывая шторку заправки. Отсюда «оба жеста открывают заправку».
 *
 * Теперь холст живёт только на приборке. На экранах с кнопками
 * (настройки, логи) он СКРЫТ — иначе перекрыл бы их элементы. Там жесты
 * ловит сам экран через prepare_screen_gestures(). */
static void canvas_set_active(bool active)
{
    if (s_canvas == NULL) {
        return;
    }
    if (active) {
        lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
        /* НЕ move_foreground: холст должен оставаться ПОД шторками,
         * иначе перехватит клики по их кнопкам. */
    } else {
        lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
    }
}

esp_err_t nav_init(lv_obj_t *home)
{
    if (home == NULL) {
        ESP_LOGE(TAG, "nav_init: home == NULL");
        return ESP_ERR_INVALID_ARG;
    }

    s_home = home;
    s_screens[0] = home;
    s_current = 0;
    s_curtain = -1;
    s_inited = true;

    /* Один прозрачный холст по центру — ловит все свайпы. */
    canvas_create();

    /* Остальные экраны создаём сразу и готовим к свайпам: листание
     * должно работать без задержки на первом переходе. */
    for (int i = 1; i < NAV_SCREEN_COUNT; i++) {
        lv_obj_t *scr = screen_get(i);
        prepare_screen_gestures(scr);
    }

    ESP_LOGI(TAG, "навигация готова: экранов %d, шторок %d",
             NAV_SCREEN_COUNT, NAV_CURTAIN_COUNT);
    return ESP_OK;
}
