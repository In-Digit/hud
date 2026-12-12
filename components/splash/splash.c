/*
 * splash — заставка: две картинки с карты по кругу. См. splash.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "splash.h"

#include <string.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#include "bsp/esp-bsp.h"
#include "lvgl.h"
#include "ui_mainScreen.h"

static const char *TAG = "SPLASH";

/* Как часто проверять готовность (мс). */
#define READY_POLL_MS   250

/* Предохранитель: если «готово» так и не пришло — снимаем заставку сами.
 * Иначе при отсутствии сети экран останется на заставке навсегда. */
#define SPLASH_MAX_MS   (30 * 1000)

static lv_obj_t *s_screen   = NULL;
static lv_obj_t *s_backdrop = NULL;   /* чёрная подложка под картинками */
static lv_obj_t *s_img[2] = { NULL, NULL };   /* два слоя под две картинки */
static int       s_loaded  = 0;               /* сколько картинок реально есть */
static lv_timer_t *s_poll  = NULL;
static splash_ready_cb_t s_ready_cb = NULL;
static bool      s_visible = false;
static int64_t   s_start_us = 0;

/* ------------------------------------------------------------------------- */

/* Анимация прозрачности: 0 -> 255 -> 0. */
static void anim_opa_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, LV_PART_MAIN);
}

/* Запустить пульсацию для одного слоя.
 * delay_ms — сдвиг фазы, чтобы картинки шли друг за другом.
 * repeat_delay — пауза между повторами (держит фазу при двух картинках). */
static void start_pulse(lv_obj_t *img, uint32_t delay_ms, uint32_t repeat_delay_ms)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, img);
    lv_anim_set_exec_cb(&a, anim_opa_cb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a, SPLASH_FADE_MS);
    lv_anim_set_playback_duration(&a, SPLASH_FADE_MS);   /* обратно */
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_repeat_delay(&a, repeat_delay_ms);
    if (delay_ms > 0) {
        lv_anim_set_delay(&a, delay_ms);
    }
    lv_anim_start(&a);
}

/* ------------------------------------------------------------------------- */

/* Проверка «пора убирать» — крутится в LVGL-контексте. */
static void poll_timer_cb(lv_timer_t *t)
{
    (void)t;

    /* Предохранитель по времени. */
    int64_t elapsed_ms = (esp_timer_get_time() - s_start_us) / 1000;
    if (elapsed_ms >= SPLASH_MAX_MS) {
        ESP_LOGW(TAG, "заставка висит %lld мс — снимаю принудительно",
                 (long long)elapsed_ms);
        splash_hide();
        return;
    }

    if (s_ready_cb != NULL && s_ready_cb()) {
        ESP_LOGI(TAG, "система готова — убираю заставку");
        splash_hide();
    }
}

/* ------------------------------------------------------------------------- */

esp_err_t splash_show(const char *path_a, const char *path_b,
                      splash_ready_cb_t ready)
{
    const char *paths[2] = { path_a, path_b };

    /* Создаём экран один раз.
     *
     * ВАЖНО: снимаем стили темы. У нас включена светлая тема LVGL по
     * умолчанию (LV_THEME_DEFAULT_DARK не задан), и её БЕЛЫЙ фон пробивался
     * в момент, когда обе картинки полностью прозрачны — на смене
     * изображений экран моргал белым/бирюзовым. */
    if (s_screen == NULL) {
        s_screen = lv_obj_create(NULL);
        lv_obj_remove_style_all(s_screen);
        lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, LV_PART_MAIN);

        /* Чёрная подложка на весь экран — гарантия, что даже если тема
         * или перерисовка покажет фон, он будет чёрным. Лежит ПОД
         * картинками (создана первой). */
        s_backdrop = lv_obj_create(s_screen);
        lv_obj_remove_style_all(s_backdrop);
        lv_obj_set_pos(s_backdrop, 0, 0);
        lv_obj_set_size(s_backdrop, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(s_backdrop, lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_backdrop, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_remove_flag(s_backdrop, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(s_backdrop, LV_OBJ_FLAG_SCROLLABLE);
    }

    /* Загружаем те картинки, что есть. Слой создаётся под каждую. */
    s_loaded = 0;
    for (int i = 0; i < 2; i++) {
        const char *p = paths[i];
        if (p == NULL || p[0] == 0) {
            continue;
        }

        lv_fs_file_t probe;
        if (lv_fs_open(&probe, p, LV_FS_MODE_RD) != LV_FS_RES_OK) {
            ESP_LOGW(TAG, "нет файла %s — пропускаю", p);
            continue;
        }
        lv_fs_close(&probe);

        lv_image_header_t hdr;
        lv_result_t r = lv_image_decoder_get_info(p, &hdr);
        if (r != LV_RESULT_OK || hdr.w == 0 || hdr.h == 0) {
            ESP_LOGE(TAG, "декодер не принял %s (res=%d)", p, (int)r);
            continue;
        }

        if (s_img[s_loaded] == NULL) {
            s_img[s_loaded] = lv_image_create(s_screen);
            lv_obj_center(s_img[s_loaded]);
        }

        lv_image_set_src(s_img[s_loaded], p);
        lv_obj_set_size(s_img[s_loaded], hdr.w, hdr.h);
        lv_obj_center(s_img[s_loaded]);
        /* Стартуем прозрачными — иначе на первом кадре будет вспышка. */
        lv_obj_set_style_opa(s_img[s_loaded], LV_OPA_TRANSP, LV_PART_MAIN);

        ESP_LOGI(TAG, "слой %d: %s (%dx%d, cf=%d)",
                 s_loaded, p, (int)hdr.w, (int)hdr.h, (int)hdr.cf);
        s_loaded++;
    }

    if (s_loaded == 0) {
        ESP_LOGW(TAG, "ни одной картинки — заставки не будет");
        return ESP_ERR_NOT_FOUND;
    }

    /* ---- Порядок важен ----
     * 1. Показать экран и СИНХРОННО отрисовать чёрный кадр.
     * 2. Прогреть кэш (декодировать картинки один раз).
     * 3. Только потом запускать анимации.
     *
     * Почему: буфер дисплея живёт в PSRAM и после включения содержит
     * МУСОР (не нули). Плюс первое декодирование PNG занимает ~500 мс.
     * Если запустить анимацию сразу, первый цикл показывал этот мусор
     * (моргание бело-бирюзовым на смене картинок). На втором цикле кэш
     * уже полон — поэтому дальше всё чисто. */

    lv_screen_load(s_screen);

    /* Немедленная полная перерисовка: затираем мусор в буфере чёрным. */
    lv_refr_now(NULL);

    /* Прогрев кэша: декодируем каждую картинку и СРАЗУ перерисовываем
     * экран. Это заставляет декодер прочитать PNG с карты и положить
     * результат в кэш. Дальше анимация работает из памяти.
     *
     * ВАЖНО: картинки остаются ПОЛНОСТЬЮ ПРОЗРАЧНЫМИ. Если выставить
     * LV_OPA_COVER, они мелькают на долю секунды перед началом анимации
     * (видно как вспышку при старте). Отрисовка прозрачного объекта всё
     * равно заставляет декодер открыть и закэшировать источник.
     *
     * (Прямой lv_image_decoder_open не используем: заголовок не входит в
     * публичный API компонента lvgl__lvgl, а отрисовка делает то же самое
     * и заодно гарантированно заполняет кэш.) */
    for (int i = 0; i < s_loaded; i++) {
        lv_obj_set_style_opa(s_img[i], LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_invalidate(s_img[i]);     /* помечаем на перерисовку */
        lv_refr_now(NULL);               /* и рисуем: декодер читает PNG */
    }
    ESP_LOGI(TAG, "кэш прогрет (%d картинки)", s_loaded);

    /* Раскладка по времени:
     *   одна картинка  -> период 2*FADE (fade in + fade out), повтор сразу;
     *   две картинки   -> период 4*FADE: A видна первые 2*FADE, B следующие
     *                     2*FADE. Фазу держим repeat_delay.
     * Итог для двух: 3 сек на картинку (1500 вперёд + 1500 назад). */
    if (s_loaded == 1) {
        start_pulse(s_img[0], 0, 0);
    } else {
        /* A: 0..2*FADE, затем пауза 2*FADE (её место занимает B). */
        start_pulse(s_img[0], 0, SPLASH_FADE_MS * 2);
        /* B: стартует через 2*FADE и тоже ждёт 2*FADE между повторами. */
        start_pulse(s_img[1], SPLASH_FADE_MS * 2, SPLASH_FADE_MS * 2);
    }

    s_visible = true;
    s_ready_cb = ready;
    s_start_us = esp_timer_get_time();

    if (s_poll == NULL) {
        s_poll = lv_timer_create(poll_timer_cb, READY_POLL_MS, NULL);
    } else {
        lv_timer_resume(s_poll);
    }

    ESP_LOGI(TAG, "заставка показана (%d картинки)", s_loaded);
    return ESP_OK;
}

esp_err_t splash_show_busy(void)
{
    return splash_show(SPLASH_IMG_A, SPLASH_IMG_B, NULL);
}

void splash_hide_async(void)
{
    if (!s_visible) {
        return;
    }
    if (bsp_display_lock(pdMS_TO_TICKS(2000))) {
        splash_hide();
        bsp_display_unlock();
    }
}

void splash_hide(void)
{
    if (!s_visible) {
        return;
    }

    /* Останавливаем анимации и таймер. */
    for (int i = 0; i < 2; i++) {
        if (s_img[i] != NULL) {
            lv_anim_delete(s_img[i], anim_opa_cb);
        }
    }
    if (s_poll != NULL) {
        lv_timer_pause(s_poll);
    }

    if (ui_mainScreen != NULL) {
        lv_screen_load(ui_mainScreen);
    }
    s_visible = false;
    s_ready_cb = NULL;
    ESP_LOGI(TAG, "заставка убрана");
}

bool splash_is_visible(void)
{
    return s_visible;
}
