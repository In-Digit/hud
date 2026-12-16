/*
 * fatigue — реализация. См. fatigue.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "fatigue.h"

#include <math.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "FATIGUE";

/* Пороги, часы. */
#define THR_C_REST    4.0f
#define THR_C_STOP    8.0f
#define THR_C_DEMAND  9.0f

#define THR_U_REST    3.0f
#define THR_U_STOP    4.0f
#define THR_U_DEMAND  5.0f

/* Полный отдых: мотор выключен дольше этого — обнуляем. */
#define REST_FULL_SEC (2 * 60 * 60)

/* Часовой пояс (Москва). */
#define TZ_OFFSET_H   3

static double s_lat = FATIGUE_LAT_DEFAULT;
static double s_lon = FATIGUE_LON_DEFAULT;

static float  s_acc_hours = 0.0f;
static bool   s_moving = false;
static bool   s_was_moving = false;

/* Стоянка. */
static int64_t  s_stop_start_us = 0;
static int64_t  s_engine_off_us = 0;
static float    s_tier_at_stop = 0.0f;
static uint32_t s_last_stop_sec = 0;
static int64_t  s_last_tick_us = 0;

/* Обстановка. */
static bool s_precip = false;
static bool s_ice = false;
static bool s_many_flashes = false;

/* Восход/закат в минутах от полуночи, -1 если нет. */
static int s_sunrise_min = -1;
static int s_sunset_min = -1;
static int s_sun_day = -1;

/* ------------------------------------------------------------------------- */
/*  Восход и закат                                                           */
/* ------------------------------------------------------------------------- */
/*
 * Считаем локально по дате и координатам — интернет не нужен.
 * Алгоритм NOAA (упрощённый), точность порядка минуты, для наших целей
 * с запасом.
 */
static bool sun_calc(int year, int month, int day,
                     double lat, double lon, int tz_h,
                     int *rise_min, int *set_min)
{
    static const int mdays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int n = day;
    for (int m = 1; m < month; m++) {
        n += mdays[m];
    }
    /* Високосный год. */
    if (month > 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) {
        n += 1;
    }

    double lng_hour = lon / 15.0;
    const double zenith = 90.833 * M_PI / 180.0;
    double lat_r = lat * M_PI / 180.0;

    int out[2];
    for (int i = 0; i < 2; i++) {
        double t = (double)n + (((i == 0) ? 6.0 : 18.0) - lng_hour) / 24.0;
        double M = (0.9856 * t) - 3.289;
        double M_r = M * M_PI / 180.0;

        double L = M + (1.916 * sin(M_r)) + (0.020 * sin(2 * M_r)) + 282.634;
        while (L < 0)    L += 360.0;
        while (L >= 360) L -= 360.0;
        double L_r = L * M_PI / 180.0;

        double RA = atan(0.91764 * tan(L_r)) * 180.0 / M_PI;
        while (RA < 0)    RA += 360.0;
        while (RA >= 360) RA -= 360.0;

        double Lq = floor(L / 90.0) * 90.0;
        double RAq = floor(RA / 90.0) * 90.0;
        RA = (RA + (Lq - RAq)) / 15.0;

        double sinDec = 0.39782 * sin(L_r);
        double cosDec = cos(asin(sinDec));

        double cosH = (cos(zenith) - (sinDec * sin(lat_r))) / (cosDec * cos(lat_r));
        if (cosH > 1.0 || cosH < -1.0) {
            return false;   /* полярный день или ночь */
        }

        double H = acos(cosH) * 180.0 / M_PI;
        H = (i == 0) ? (360.0 - H) : H;
        H /= 15.0;

        double T = H + RA - (0.06571 * t) - 6.622;
        double UT = T - lng_hour;
        while (UT < 0)   UT += 24.0;
        while (UT >= 24) UT -= 24.0;

        double local = UT + (double)tz_h;
        while (local < 0)   local += 24.0;
        while (local >= 24) local -= 24.0;

        out[i] = (int)(local * 60.0 + 0.5);
    }

    *rise_min = out[0];
    *set_min = out[1];
    return true;
}

static void refresh_sun(void)
{
    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);

    if (tm_utc.tm_mday == s_sun_day) {
        return;   /* уже посчитано на сегодня */
    }

    int rise, set;
    if (sun_calc(tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
                 s_lat, s_lon, TZ_OFFSET_H, &rise, &set)) {
        s_sunrise_min = rise;
        s_sunset_min = set;
        s_sun_day = tm_utc.tm_mday;
        ESP_LOGI(TAG, "восход %02d:%02d, закат %02d:%02d",
                 rise / 60, rise % 60, set / 60, set % 60);
    } else {
        s_sunrise_min = -1;
        s_sunset_min = -1;
        s_sun_day = tm_utc.tm_mday;
        ESP_LOGW(TAG, "восход/закат не определены (полярный день/ночь?)");
    }
}

/* ------------------------------------------------------------------------- */
/*  Выбор расписания                                                         */
/* ------------------------------------------------------------------------- */

static bool is_uncomfortable(void)
{
    /* Осадки в любое время суток — уже некомфортно. */
    if (s_precip) {
        return true;
    }

    refresh_sun();

    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    int local_min = ((tm_utc.tm_hour + TZ_OFFSET_H) % 24) * 60 + tm_utc.tm_min;

    /* Ночь 00:00-04:00 — комфортная зона, но вспышки фар переводят
     * на некомфортную таблицу. */
    if (local_min < 4 * 60) {
        return s_many_flashes;
    }

    /* 04:00 - восход: самые тяжёлые предрассветные часы. */
    int rise = (s_sunrise_min >= 0) ? s_sunrise_min : 6 * 60;
    if (local_min < rise) {
        return true;
    }

    /* Восход - закат: день. */
    int set = (s_sunset_min >= 0) ? s_sunset_min : 20 * 60;
    if (local_min < set) {
        return false;
    }

    /* Закат - полночь: вечер. */
    return true;
}

/* ------------------------------------------------------------------------- */
/*  Уровень и восстановление                                                 */
/* ------------------------------------------------------------------------- */

static fatigue_level_t level_for(float hours, bool unc)
{
    if (unc) {
        if (hours >= THR_U_DEMAND) return FATIGUE_DEMAND;
        if (hours >= THR_U_STOP)   return FATIGUE_STOP;
        if (hours >= THR_U_REST)   return FATIGUE_REST;
    } else {
        if (hours >= THR_C_DEMAND) return FATIGUE_DEMAND;
        if (hours >= THR_C_STOP)   return FATIGUE_STOP;
        if (hours >= THR_C_REST)   return FATIGUE_REST;
    }
    return FATIGUE_NONE;
}

/* Восстановление по длительности стоянки и уровню, на котором она началась. */
static float recovery_for(uint32_t stop_sec, uint32_t engine_off_sec, bool unc, float tier)
{
    float rec = 0.0f;

    if (unc) {
        if (tier >= THR_U_STOP) {          /* уровень 2 и выше */
            if (stop_sec >= 30 * 60)      rec = 1.5f;
            else if (stop_sec >= 20 * 60) rec = 1.0f;
            else if (stop_sec >= 10 * 60) rec = 0.5f;
        } else {                           /* уровень 1 */
            if (stop_sec >= 20 * 60)      rec = 1.5f;
            else if (stop_sec >= 10 * 60) rec = 0.5f;
        }
    } else {
        if (tier >= THR_C_STOP) {          /* уровень 2 и выше */
            if (stop_sec >= 30 * 60)      rec = 2.0f;
            else if (stop_sec >= 20 * 60) rec = 1.0f;
            else if (stop_sec >= 10 * 60) rec = 0.5f;
        } else {                           /* уровень 1 */
            if (stop_sec >= 20 * 60)      rec = 2.0f;
            else if (stop_sec >= 10 * 60) rec = 1.0f;
        }
    }

    /* Заглушенный мотор 15+ минут даёт минимум два часа отдыха. */
    if (engine_off_sec >= 15 * 60 && rec < 2.0f) {
        rec = 2.0f;
    }

    return rec;
}

/* ------------------------------------------------------------------------- */
/*  Публичное                                                                */
/* ------------------------------------------------------------------------- */

void fatigue_init(void)
{
    s_acc_hours = 0.0f;
    s_moving = false;
    s_was_moving = false;
    s_stop_start_us = 0;
    s_engine_off_us = 0;
    s_tier_at_stop = 0.0f;
    s_last_tick_us = 0;
    s_sun_day = -1;
    ESP_LOGI(TAG, "модель усталости готова");
}

void fatigue_set_coords(double lat, double lon)
{
    /* Сбрасываем пересчёт только если координаты РЕАЛЬНО изменились.
     * Иначе вызов из таймера (10 раз в секунду) заставлял бы считать
     * восход/закат на каждом тике — и забивал лог. */
    double dlat = s_lat - lat;
    double dlon = s_lon - lon;
    if (dlat < 0) dlat = -dlat;
    if (dlon < 0) dlon = -dlon;
    if (dlat < 0.01 && dlon < 0.01) {
        return;
    }
    s_lat = lat;
    s_lon = lon;
    s_sun_day = -1;   /* пересчитать один раз */
}

void fatigue_set_weather(bool precipitation, bool ice)
{
    if (s_precip != precipitation || s_ice != ice) {
        ESP_LOGI(TAG, "погода: осадки=%d гололёд=%d", (int)precipitation, (int)ice);
    }
    s_precip = precipitation;
    s_ice = ice;
}

void fatigue_set_flashes(bool many)
{
    if (s_many_flashes != many) {
        ESP_LOGI(TAG, "вспышки встречных фар: %s", many ? "много" : "мало");
    }
    s_many_flashes = many;
}

void fatigue_tick(bool moving, bool engine)
{
    /* ВАЖНО: считаем по реальному времени, а не по числу вызовов.
     * Таймер приборки тикает 10 раз в секунду, и «одна секунда = один
     * вызов» дало бы усталость в десять раз быстрее. */
    int64_t now_us = esp_timer_get_time();
    if (s_last_tick_us == 0) {
        s_last_tick_us = now_us;
        return;
    }
    int64_t dt_us = now_us - s_last_tick_us;
    s_last_tick_us = now_us;

    float dt_s = (float)dt_us / 1000000.0f;
    if (dt_s <= 0.0f) {
        return;
    }
    if (dt_s > 60.0f) {
        dt_s = 60.0f;   /* защита от долгой паузы/сна */
    }

    s_moving = moving;
    bool unc = is_uncomfortable();

    if (moving) {
        /* Едем: копим. Гололёд удваивает накопление. */
        float rate = s_ice ? 2.0f : 1.0f;
        s_acc_hours += (rate * dt_s) / 3600.0f;

        /* Закончилась стоянка — применить восстановление. */
        if (!s_was_moving && s_stop_start_us != 0) {
            uint32_t stop_sec = (uint32_t)((now_us - s_stop_start_us) / 1000000LL);
            uint32_t off_sec = (uint32_t)(s_engine_off_us / 1000000LL);
            s_last_stop_sec = stop_sec;

            if (off_sec >= REST_FULL_SEC) {
                ESP_LOGI(TAG, "долгий отдых %lu мин — усталость обнулена",
                         (unsigned long)(off_sec / 60));
                s_acc_hours = 0.0f;
            } else {
                float rec = recovery_for(stop_sec, off_sec, unc, s_tier_at_stop);
                if (rec > 0.0f) {
                    s_acc_hours -= rec;
                    if (s_acc_hours < 0.0f) s_acc_hours = 0.0f;
                    ESP_LOGI(TAG, "стоянка %lu мин (мотор выкл %lu мин) — минус %.1f ч, осталось %.1f ч",
                             (unsigned long)(stop_sec / 60),
                             (unsigned long)(off_sec / 60),
                             rec, s_acc_hours);
                }
            }
            s_stop_start_us = 0;
            s_engine_off_us = 0;
        }
        s_was_moving = true;
    } else {
        /* Стоим: засекаем начало стоянки и копим время с выключенным мотором. */
        if (s_was_moving || s_stop_start_us == 0) {
            s_stop_start_us = now_us;
            s_tier_at_stop = s_acc_hours;
            s_engine_off_us = 0;
            s_was_moving = false;
        }
        if (!engine) {
            s_engine_off_us += dt_us;
        }
    }
}

float fatigue_hours(void) { return s_acc_hours; }

fatigue_level_t fatigue_level(void)
{
    return level_for(s_acc_hours, is_uncomfortable());
}

float fatigue_demand_hours(void)
{
    return is_uncomfortable() ? THR_U_DEMAND : THR_C_DEMAND;
}

bool fatigue_is_uncomfortable(void) { return is_uncomfortable(); }

uint32_t fatigue_last_stop_sec(void) { return s_last_stop_sec; }
