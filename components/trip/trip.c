/*
 * trip — учёт поездки и заезда. См. trip.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "trip.h"

#include <string.h>
#include <time.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "TRIP";

#define NVS_NS    "hud"
#define NVS_KEY   "trip"
#define SCHEMA_V  2

/* Порог «мотор работает» — как в drive_state (ENGINE_RPM_MIN = 650),
 * но здесь мы получаем готовый флаг engine, поэтому константа не нужна. */

/* ------------------------------------------------------------------------- */
/*  Состояние                                                                */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t  ver;

    /* --- Поездка (переживает перезагрузку) --- */
    uint32_t number;          /* сквозной номер поездки */
    uint32_t start_utc;       /* время старта (unix) */
    uint64_t start_fuel_ml;   /* счётчик топлива на старте */
    uint64_t start_dist_m;    /* счётчик пробега на старте */
    uint32_t max_speed;       /* макс скорость */
    uint32_t engine_sec;      /* мотор работал */
    uint32_t moving_sec;      /* ехали */
    uint32_t idle_sec;        /* стояли с мотором */
    uint32_t stops;           /* сколько раз глох */

    /* --- Текущий заезд --- */
    uint32_t drive_no;        /* номер заезда внутри поездки */
    uint32_t drive_start_utc;
    uint64_t drive_start_fuel_ml;
    uint64_t drive_start_dist_m;
    uint32_t drive_max_speed;
    uint32_t drive_engine_sec;
    uint32_t drive_moving_sec;
    uint32_t drive_idle_sec;

    /* --- Текущее состояние (не переживает перезагрузку) --- */
    bool     active;          /* поездка идёт */
    bool     engine;          /* мотор работал на прошлом тике */
    bool     in_drive;        /* заезд идёт */
    int32_t  off_sec;         /* секунд с остановки мотора */

    /* ---- Защита от неверных баз ----
     * Если база пробега не выставлена (0 или мусор), dist_m считался бы
     * от нуля счётчика — то есть от всей жизни машины (895 км вместо 15).
     * Тогда средняя скорость выходила дикой (выше максимальной).
     * Флаг ставится при старте поездки/заезда и снимается при закрытии. */
    bool     bases_valid;
    bool     drive_bases_valid;

    /* ---- Ручная поездка ----
     * Начата кнопкой — закрывается ТОЛЬКО кнопкой. Автозакрытие по
     * 15 минутам простоя к ней не применяется. */
    bool     manual;

    /* Последняя известная цена топлива, ₽/л (0 = неизвестна). */
    float    fuel_price;
} trip_state_t;

static trip_state_t s_st;
static SemaphoreHandle_t s_lock = NULL;
static int64_t s_last_save_us = 0;

/* Последние значения счётчиков от роутера. */
static uint64_t s_fuel_ml = 0;
static uint64_t s_dist_m  = 0;
static bool     s_counters_ok = false;

/* Пауза записи в NVS (на время обновления прошивки). */
static volatile bool s_paused = false;

/* ---- Время ----
 * trip_tick вызывается из таймера приборки (100 мс), а НЕ раз в секунду.
 * Раньше каждый вызов прибавлял +1 сек — время раздувалось в 10 раз:
 * «в движении 6ч42мин» при реальных 40 минутах, средняя скорость 5 км/ч
 * при максимуме 101. Теперь считаем РЕАЛЬНУЮ дельту между тиками.
 *
 * Дробные части копим в аккумуляторах и раз в тик переносим в целые
 * секунды состояния (uint32 в NVS). После загрузки из NVS аккумуляторы
 * инициализируются сохранёнными значениями. */
static int64_t s_last_tick_us = 0;
static double  s_acc_engine   = 0.0;
static double  s_acc_moving   = 0.0;
static double  s_acc_idle     = 0.0;
static double  s_acc_d_engine = 0.0;
static double  s_acc_d_moving = 0.0;
static double  s_acc_d_idle   = 0.0;

/* Аккумулятор простоя мотора. off_sec — целые секунды в NVS, но dt между
 * тиками (100 мс) равен ~0.1, и (int32_t)0.1 = 0 — off_sec НИКОГДА не рос,
 * поездка не закрывалась. Копим дробно, как engine/moving/idle. */
static double  s_acc_off      = 0.0;

/* Максимальная дельта одного тика: если пауза больше (сервисный режим,
 * подвисание) — считаем не более 5 сек, чтобы не наврать. */
#define TRIP_MAX_DT_SEC  5.0

/* ------------------------------------------------------------------------- */
/*  NVS                                                                      */
/* ------------------------------------------------------------------------- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_blob(h, NVS_KEY, &s_st, sizeof(s_st)) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
    s_last_save_us = esp_timer_get_time();
}

static void load(void)
{
    memset(&s_st, 0, sizeof(s_st));
    s_st.ver = SCHEMA_V;

    nvs_handle_t h;
    size_t len = sizeof(s_st);
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        trip_state_t tmp;
        if (nvs_get_blob(h, NVS_KEY, &tmp, &len) == ESP_OK &&
            len == sizeof(tmp) && tmp.ver == SCHEMA_V) {
            s_st = tmp;

            /* После перезагрузки мотор мог быть заглушен — состояние
             * «двигались» не восстанавливаем, но поездку сохраняем. */
            s_st.engine = false;
            s_st.in_drive = false;
            s_st.off_sec = 0;

            /* ---- Санитарная проверка времени ----
             * Прошлый баг (аккумуляция «+1 сек за вызов таймера» вместо
             * реальной дельты) раздувал time-поля в 10 раз и эти значения
             * ушли в NVS. Пробег и расход от времени не зависят — они
             * верны и сохранены. Время же проверяем на правдоподобность:
             * мотор не мог работать дольше, чем прошло с момента старта.
             *
             * Если engine_sec > 2 × (сейчас − старт) — данные от старого
             * бага: обнуляем ТОЛЬКО время, пробег/расход не трогаем. */
            uint32_t now_utc = (uint32_t)time(NULL);
            uint32_t elapsed = (s_st.start_utc != 0 && now_utc > s_st.start_utc)
                               ? (now_utc - s_st.start_utc) : 0;
            if (elapsed > 60 && s_st.engine_sec > elapsed * 2) {
                ESP_LOGW(TAG, "время в NVS раздуто (engine=%lu c при elapsed=%lu c) "
                              "— данные старого бага, обнуляю время "
                              "(пробег/расход сохранены)",
                         (unsigned long)s_st.engine_sec, (unsigned long)elapsed);
                s_st.engine_sec = 0;
                s_st.moving_sec = 0;
                s_st.idle_sec   = 0;
                s_st.drive_engine_sec = 0;
                s_st.drive_moving_sec = 0;
                s_st.drive_idle_sec   = 0;

                /* Длительность считается от start_utc, а время — с нуля.
                 * Чтобы числа не противоречили друг другу (длительность
                 * 1ч34м при «в движении 0 мин»), перезапускаем отсчёт:
                 * старт = сейчас. Пробег и расход НЕ трогаем — их базы
                 * (start_dist_m / start_fuel_ml) остаются, поэтому
                 * накопленные километры и литры сохранятся. */
                s_st.start_utc        = now_utc;
                s_st.drive_start_utc  = now_utc;
            }

            /* Аккумуляторы времени стартуют от сохранённых секунд —
             * иначе первый тик после загрузки затёр бы накопленное. */
            s_acc_engine   = (double)s_st.engine_sec;
            s_acc_moving   = (double)s_st.moving_sec;
            s_acc_idle     = (double)s_st.idle_sec;
            s_acc_d_engine = (double)s_st.drive_engine_sec;
            s_acc_d_moving = (double)s_st.drive_moving_sec;
            s_acc_d_idle   = (double)s_st.drive_idle_sec;
            s_acc_off      = (double)s_st.off_sec;

            ESP_LOGI(TAG, "состояние восстановлено: поездка #%lu, заезд %lu",
                     (unsigned long)s_st.number, (unsigned long)s_st.drive_no);
        }
        nvs_close(h);
    }

    if (s_st.number == 0) {
        s_st.number = 1;
    }
}

/* ------------------------------------------------------------------------- */
/*  Расчёты                                                                  */
/* ------------------------------------------------------------------------- */

static void fill_stats(trip_stats_t *o, bool for_drive)
{
    memset(o, 0, sizeof(*o));

    uint64_t start_fuel = for_drive ? s_st.drive_start_fuel_ml : s_st.start_fuel_ml;
    uint64_t start_dist = for_drive ? s_st.drive_start_dist_m  : s_st.start_dist_m;

    /* Базы должны быть выставлены: иначе dist_m посчитался бы от нуля
     * счётчика (вся жизнь машины), и средняя скорость вышла бы дикой. */
    bool bases_ok = for_drive ? s_st.drive_bases_valid : s_st.bases_valid;
    if (!bases_ok || !s_counters_ok ||
        s_fuel_ml < start_fuel || s_dist_m < start_dist) {
        return;   /* данные недостоверны — не показываем ерунду */
    }

    uint32_t fuel_ml = (uint32_t)(s_fuel_ml - start_fuel);
    uint32_t dist_m  = (uint32_t)(s_dist_m - start_dist);

    o->valid        = true;
    o->fuel_ml      = fuel_ml;
    o->distance_m   = dist_m;
    o->max_speed    = for_drive ? s_st.drive_max_speed : s_st.max_speed;
    o->engine_sec   = for_drive ? s_st.drive_engine_sec : s_st.engine_sec;
    o->moving_sec   = for_drive ? s_st.drive_moving_sec : s_st.moving_sec;
    o->idle_sec     = for_drive ? s_st.drive_idle_sec   : s_st.idle_sec;

    uint32_t start_utc = for_drive ? s_st.drive_start_utc : s_st.start_utc;
    uint32_t now_utc = (uint32_t)time(NULL);
    if (start_utc != 0 && now_utc > start_utc) {
        o->duration_sec = now_utc - start_utc;
    } else {
        o->duration_sec = o->engine_sec;
    }

    /* ---- Средняя скорость ----
     * Считаем как пробег / время в движении. Средняя ФИЗИЧЕСКИ не может
     * быть выше максимальной — если получилось так, значит данные
     * рассогласованы (обычно кривая база пробега). Подрезаем и пишем
     * предупреждение, чтобы не показывать абсурд на приборке. */
    if (o->moving_sec > 0) {
        o->avg_speed = ((float)dist_m / 1000.0f) /
                       ((float)o->moving_sec / 3600.0f);

        if (o->max_speed > 0 && o->avg_speed > (float)o->max_speed) {
            static int64_t s_warn_us = 0;
            int64_t now_us = esp_timer_get_time();
            if (now_us - s_warn_us > 10LL * 1000000LL) {
                s_warn_us = now_us;
                ESP_LOGW(TAG, "средняя %.1f > максимальной %lu — "
                              "рассогласование (dist=%lu м, moving=%lu с, "
                              "start_dist=%llu) — подрезаю",
                         (double)o->avg_speed, (unsigned long)o->max_speed,
                         (unsigned long)dist_m, (unsigned long)o->moving_sec,
                         (unsigned long long)start_dist);
            }
            o->avg_speed = (float)o->max_speed;
        }
    }

    /* ---- Стоимость поездки по последней известной цене ---- */
    if (s_st.fuel_price > 0.01f) {
        o->cost = (float)o->fuel_ml / 1000.0f * s_st.fuel_price;
    }

    /* л/100 км */
    if (dist_m > 100) {
        o->l100 = ((float)fuel_ml / 1000.0f) / ((float)dist_m / 100000.0f);
    }
}

/* ------------------------------------------------------------------------- */
/*  Тик                                                                      */
/* ------------------------------------------------------------------------- */

static void start_trip_locked(void)
{
    memset(&s_st.max_speed, 0, sizeof(s_st.max_speed));
    s_st.start_utc     = (uint32_t)time(NULL);
    s_st.start_fuel_ml = s_fuel_ml;
    s_st.start_dist_m  = s_dist_m;
    s_st.max_speed     = 0;
    s_st.engine_sec    = 0;
    s_st.moving_sec    = 0;
    s_st.idle_sec      = 0;
    s_st.stops         = 0;
    s_st.active        = true;
    s_st.bases_valid   = true;
    s_st.off_sec       = 0;
    s_acc_engine = 0.0;
    s_acc_moving = 0.0;
    s_acc_idle   = 0.0;
    s_acc_off    = 0.0;

    s_st.drive_no = 0;

    ESP_LOGI(TAG, "ПОЕЗДКА #%lu начата (топливо=%llu мл, пробег=%llu м)",
             (unsigned long)s_st.number,
             (unsigned long long)s_fuel_ml,
             (unsigned long long)s_dist_m);
    save();
}

static void start_drive_locked(void)
{
    s_st.drive_no++;
    s_st.drive_start_utc     = (uint32_t)time(NULL);
    s_st.drive_start_fuel_ml = s_fuel_ml;
    s_st.drive_start_dist_m  = s_dist_m;
    s_st.drive_max_speed     = 0;
    s_st.drive_engine_sec    = 0;
    s_st.drive_moving_sec    = 0;
    s_st.drive_idle_sec      = 0;
    s_st.in_drive            = true;
    s_st.drive_bases_valid   = true;
    s_acc_d_engine = 0.0;
    s_acc_d_moving = 0.0;
    s_acc_d_idle   = 0.0;

    ESP_LOGI(TAG, "заезд %lu начат (поездка #%lu)",
             (unsigned long)s_st.drive_no, (unsigned long)s_st.number);
    save();
}

static void close_trip_locked(void)
{
    ESP_LOGI(TAG, "ПОЕЗДКА #%lu закрыта: мотор %.0f мин, ехали %.0f мин, "
                  "пробег %.1f км, топливо %.2f л",
             (unsigned long)s_st.number,
             (double)s_st.engine_sec / 60.0,
             (double)s_st.moving_sec / 60.0,
             (double)(s_dist_m - s_st.start_dist_m) / 1000.0,
             (double)(s_fuel_ml - s_st.start_fuel_ml) / 1000.0);

    s_st.active = false;
    s_st.in_drive = false;
    s_st.number++;        /* следующая поездка — новый номер */

    /* Точки старта обнуляем: при следующем старте возьмём актуальные.
     * bases_valid снимаем — иначе статистика считалась бы от нуля. */
    s_st.start_fuel_ml = 0;
    s_st.start_dist_m  = 0;
    s_st.bases_valid   = false;
    s_st.drive_bases_valid = false;
    s_st.in_drive      = false;
    s_st.manual        = false;
    s_st.off_sec       = 0;
    s_acc_off          = 0.0;

    save();
}

void trip_tick(bool engine, int speed,
               uint64_t fuel_ml, uint64_t dist_m, bool counters_ok)
{
    if (s_lock == NULL) {
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return;
    }

    s_fuel_ml = fuel_ml;
    s_dist_m  = dist_m;
    s_counters_ok = counters_ok;

    bool need_save = false;

    /* ---- Реальная дельта времени между тиками ---- */
    int64_t now_us = esp_timer_get_time();
    double dt_sec = 0.0;
    if (s_last_tick_us != 0) {
        dt_sec = (double)(now_us - s_last_tick_us) / 1000000.0;
        if (dt_sec < 0.0)  dt_sec = 0.0;
        if (dt_sec > TRIP_MAX_DT_SEC) dt_sec = TRIP_MAX_DT_SEC;
    }
    s_last_tick_us = now_us;

    if (engine) {
        /* Мотор работает. */
        if (!s_st.active) {
            start_trip_locked();
        }
        if (!s_st.in_drive) {
            start_drive_locked();
        }

        s_st.off_sec = 0;

        /* Накопление времени — РЕАЛЬНЫМИ секундами, а не «+1 за вызов». */
        s_acc_engine   += dt_sec;
        s_acc_d_engine += dt_sec;
        if (speed > 3) {
            s_acc_moving += dt_sec;
            s_acc_d_moving += dt_sec;
        } else {
            s_acc_idle += dt_sec;
            s_acc_d_idle += dt_sec;
        }
        s_st.engine_sec         = (uint32_t)s_acc_engine;
        s_st.drive_engine_sec   = (uint32_t)s_acc_d_engine;
        s_st.moving_sec         = (uint32_t)s_acc_moving;
        s_st.drive_moving_sec   = (uint32_t)s_acc_d_moving;
        s_st.idle_sec           = (uint32_t)s_acc_idle;
        s_st.drive_idle_sec     = (uint32_t)s_acc_d_idle;

        /* Максимумы. */
        if ((uint32_t)speed > s_st.max_speed) {
            s_st.max_speed = (uint32_t)speed;
        }
        if ((uint32_t)speed > s_st.drive_max_speed) {
            s_st.drive_max_speed = (uint32_t)speed;
        }

    } else {
        /* Мотор заглушен. */
        if (s_st.in_drive) {
            s_st.in_drive = false;
            s_st.stops++;
            ESP_LOGI(TAG, "заезд %lu завершён (поездка #%lu продолжается)",
                     (unsigned long)s_st.drive_no, (unsigned long)s_st.number);
            need_save = true;
        }

        if (s_st.active) {
            /* off_sec тоже копим реальной дельтой: раньше +1 за вызов
             * (100 мс) превращало 15 минут простоя в 1.5 минуты —
             * поездка закрывалась в 10 раз раньше срока. */
            s_acc_off += dt_sec;          /* дробно! */
            s_st.off_sec = (int32_t)s_acc_off;

            /* Мотор молчал 15 минут — поездка закончена.
             * НО: РУЧНУЮ поездку автоматически не закрываем никогда.
             * Человек начал её кнопкой — пусть кнопкой и закончит. */
            if (!s_st.manual &&
                s_st.off_sec >= TRIP_STOP_MINUTES * 60) {
                close_trip_locked();
                need_save = false;   /* close_trip уже сохранил */
            }
        }
    }

    s_st.engine = engine;

    /* Периодическое сохранение — чтобы перезагрузка не потеряла накопленное.
     * На время OTA запись в NVS приостановлена (s_paused). */
    int64_t now = esp_timer_get_time();
    if (!s_paused &&
        (need_save || (s_st.active && (now - s_last_save_us) > TRIP_SAVE_PERIOD_MS * 1000LL))) {
        save();
    }

    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------------- */
/*  Публичные геттеры                                                        */
/* ------------------------------------------------------------------------- */

esp_err_t trip_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        load();
        xSemaphoreGive(s_lock);
    }

    ESP_LOGI(TAG, "учёт поездок готов (поездка #%lu, активна=%d)",
             (unsigned long)s_st.number, (int)s_st.active);
    return ESP_OK;
}

void trip_get_stats(trip_stats_t *out)
{
    if (out == NULL) return;
    if (s_lock == NULL || !s_st.active) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        fill_stats(out, false);
        xSemaphoreGive(s_lock);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

void trip_get_drive(trip_stats_t *out)
{
    if (out == NULL) return;
    if (s_lock == NULL || !s_st.in_drive) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        fill_stats(out, true);
        xSemaphoreGive(s_lock);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

bool trip_is_active(void)
{
    return s_st.active;
}

uint32_t trip_number(void)
{
    return s_st.number;
}

uint32_t trip_drive_number(void)
{
    return s_st.drive_no;
}

uint32_t trip_start_utc(void)
{
    return s_st.start_utc;
}

esp_err_t trip_start_manual(void)
{
    if (s_lock == NULL) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    /* Если уже идёт поездка — закрываем её и начинаем новую. */
    if (s_st.active) {
        ESP_LOGW(TAG, "ручной старт: закрываю поездку #%lu",
                 (unsigned long)s_st.number);
        s_st.active = false;
        s_st.in_drive = false;
        s_st.number++;
    }

    start_trip_locked();
    s_st.manual = true;          /* закрыть можно только вручную */

    /* Заезд тоже начинаем сразу — человек нажал кнопку осознанно. */
    start_drive_locked();

    ESP_LOGW(TAG, "РУЧНАЯ поездка #%lu начата (автозакрытие отключено)",
             (unsigned long)s_st.number);

    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void trip_finish_manual(void)
{
    if (s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        return;
    }

    if (!s_st.active) {
        ESP_LOGW(TAG, "завершать нечего — поездка не идёт");
        xSemaphoreGive(s_lock);
        return;
    }

    ESP_LOGW(TAG, "РУЧНОЕ завершение поездки #%lu",
             (unsigned long)s_st.number);
    close_trip_locked();

    xSemaphoreGive(s_lock);
}

bool trip_is_manual(void)
{
    return s_st.manual;
}

void trip_set_paused(bool paused)
{
    s_paused = paused;
    ESP_LOGI(TAG, "запись в NVS %s", paused ? "приостановлена" : "возобновлена");
}

void trip_set_fuel_price(float price_per_l)
{
    if (price_per_l < 0.0f) return;

    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (fabsf(s_st.fuel_price - price_per_l) > 0.001f) {
            s_st.fuel_price = price_per_l;
            ESP_LOGI(TAG, "цена топлива для стоимости: %.2f руб/л",
                     (double)price_per_l);
        }
        xSemaphoreGive(s_lock);
    }
}

void trip_reset(void)
{
    if (s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }

    ESP_LOGW(TAG, "СБРОС поездки #%lu (заезд %lu): пробег %.1f км, топливо %.2f л",
             (unsigned long)s_st.number, (unsigned long)s_st.drive_no,
             (double)(s_dist_m - s_st.start_dist_m) / 1000.0,
             (double)(s_fuel_ml - s_st.start_fuel_ml) / 1000.0);

    /* Сбрасываем и поездку, и заезд, и ВСЕ накопители времени.
     * Аккумуляторы тоже обнуляем — иначе следующий старт начнёт
     * отсчёт от старых значений. */
    s_st.active   = false;
    s_st.in_drive = false;
    s_st.number++;
    s_st.drive_no = 0;
    s_st.manual   = false;
    s_st.bases_valid       = false;
    s_st.drive_bases_valid = false;

    s_st.engine_sec = 0;
    s_st.moving_sec = 0;
    s_st.idle_sec   = 0;
    s_st.max_speed  = 0;
    s_st.stops      = 0;
    s_st.off_sec    = 0;
    s_acc_off       = 0.0;

    s_st.drive_engine_sec = 0;
    s_st.drive_moving_sec = 0;
    s_st.drive_idle_sec   = 0;
    s_st.drive_max_speed  = 0;

    s_acc_engine   = 0.0;
    s_acc_moving   = 0.0;
    s_acc_idle     = 0.0;
    s_acc_d_engine = 0.0;
    s_acc_d_moving = 0.0;
    s_acc_d_idle   = 0.0;

    s_last_tick_us = 0;

    save();
    xSemaphoreGive(s_lock);
}
