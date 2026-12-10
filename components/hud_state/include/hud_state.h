/*
 * hud_state — состояние модуля HUD.
 *
 * Структура перенесена из CarData дашборда ЦЕЛИКОМ, включая поля, которые
 * сейчас не используются. Причина: этот же набор живёт в пк-мозге
 * (FionaState) и в дашборде — это общий канон состояния системы,
 * а не «структура для отрисовки». Избыточность здесь — плата за
 * совместимость: когда появится мозг, говорить будем об одном и том же.
 *
 * Части структуры:
 *   1. Настройки отображения — цвета, пороги цвета, диапазоны шкал.
 *      Заполняются из ui_config.json на SD-карте.
 *   2. Текущие значения — то, что приходит из потока 0xAA.
 *   3. Флаги изменений — чтобы не перерисовывать зря.
 *   4. Задел — поездки, калибровки, климат. Поля есть, не используются.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Дефолты. Взяты из ui_config.json, на которых Алексей ездил полгода.
 *
 * ВНИМАНИЕ: в CarData.h заголовке стоят ДРУГИЕ значения топлива (5/10),
 * но в реальной работе использовались 15/7 из ui_config.json.
 * Здесь — рабочие, а не из заголовка.
 * ========================================================================== */

#define HUD_COLOR_CYAN    0x00f3ff
#define HUD_COLOR_ORANGE  0xff7800
#define HUD_COLOR_RED     0xff3333
#define HUD_COLOR_GREEN   0x00ff00
#define HUD_COLOR_BLUE    0x0000ff
#define HUD_COLOR_YELLOW  0xffff00
#define HUD_COLOR_STALE   0x808080   /* не свежие данные — серый */

#define HUD_FUEL_YELLOW_THRESHOLD  15.0f
#define HUD_FUEL_RED_THRESHOLD      7.0f
#define HUD_FUEL_CRITICAL_THRESHOLD 5.0f
#define HUD_USEFUL_TANK_LITERS     55.0f

#define HUD_BATT_LOW_THRESHOLD  10.5f
#define HUD_BATT_HIGH_THRESHOLD 14.7f

#define HUD_TEMP_COLD    85
#define HUD_TEMP_NORMAL  98
#define HUD_TEMP_WARM   103
#define HUD_TEMP_HOT    110

#define HUD_SPEED_LOW       20
#define HUD_SPEED_MID_LOW   35
#define HUD_SPEED_MID_HIGH  40
#define HUD_SPEED_HIGH_LOW  55
#define HUD_SPEED_HIGH_HIGH 60
#define HUD_SPEED_VHIGH_LOW  110
#define HUD_SPEED_VHIGH_HIGH 130

#define HUD_RPM_BLUE_MAX   650
#define HUD_RPM_CYAN_MAX  2700
#define HUD_RPM_YELLOW_MAX 3300

#define HUD_LPH_BLUE_MAX     5
#define HUD_LPH_CYAN_MAX    10
#define HUD_LPH_YELLOW_MAX  20

/* Диапазоны шкал. */
#define HUD_FUEL_MIN 0
#define HUD_FUEL_MAX 50
#define HUD_FUEL_STEP 1
#define HUD_RANGE_MIN 0
#define HUD_RANGE_MAX 500
#define HUD_RANGE_STEP 1
#define HUD_BATT_MIN 7.0f
#define HUD_BATT_MAX 16.5f
#define HUD_BATT_STEP 0.1f
#define HUD_TEMP_MIN -30
#define HUD_TEMP_MAX 130
#define HUD_TEMP_STEP 1
#define HUD_SPEED_MIN 0
#define HUD_SPEED_MAX 220
#define HUD_SPEED_STEP 1
#define HUD_RPM_MIN 0
#define HUD_RPM_MAX 7000
#define HUD_RPM_STEP 1
#define HUD_TRIPM_MIN 0
#define HUD_TRIPM_MAX 3000
#define HUD_TRIPM_STEP 1
#define HUD_LPH_MIN 0
#define HUD_LPH_MAX 30
#define HUD_LPH_STEP 0.1f

/* Флаги калибровки топлива. */
#define HUD_FUEL_CALIB_NONE          0x00
#define HUD_FUEL_CALIB_NO_FIRST_FULL 0x01
#define HUD_FUEL_CALIB_ACCUMULATING  0x02
#define HUD_FUEL_CALIB_DONE          0x04
#define HUD_FUEL_CALIB_LIMITED       0x08

/* ============================================================================
 * Подструктуры (задел на будущее, перенесены как есть)
 * ========================================================================== */

typedef struct {
    uint32_t start_time;
    uint8_t  status;
    uint32_t duration_sec;
    uint32_t pause_sec;
    uint16_t pause_count;
    uint32_t distance_m;
    uint16_t fuel_x100;
    uint16_t max_speed;
    uint16_t max_lph_x100;
    uint32_t warmup_sec;
    uint16_t avg_throttle_rel_x100;
    uint16_t max_throttle_rel;
    uint16_t aggressive_count;
    uint16_t full_throttle_count;
    uint32_t moving_time_sec;
    bool     valid;
} hud_trip_stats_t;

typedef struct {
    uint32_t date;
    uint8_t  valid_flag;
    uint32_t engine_sec;
    uint32_t distance_m;
    uint16_t fuel_x100;
    uint16_t max_speed;
    uint16_t max_lph_x100;
    uint32_t first_start_time;
    uint32_t last_stop_time;
    uint8_t  trip_count;
    uint8_t  drive_count;
    uint16_t avg_throttle_rel_x100;
    uint16_t max_throttle_rel;
    uint32_t warmup_sec;
    uint16_t aggressive_count;
    uint16_t full_throttle_count;
    uint32_t moving_time_sec;
    bool     valid;
} hud_day_stats_t;

typedef struct {
    uint32_t timestamp;
    float    liters;
    float    price;
    uint32_t odo_km;
    float    cost;
    bool     calibration;
} hud_refuel_record_t;

typedef struct {
    uint32_t start_time;
    uint32_t end_time;
    uint32_t duration_sec;
    uint32_t distance_m;
    uint16_t fuel_x100;
    uint16_t max_speed;
    uint16_t max_lph_x100;
    uint16_t avg_throttle_rel_x100;
    uint16_t max_throttle_rel;
    uint16_t aggressive_count;
    uint16_t full_throttle_count;
    uint32_t warmup_sec;
    uint32_t moving_time_sec;
    bool     valid;
} hud_drive_cycle_t;

/* ============================================================================
 * Главная структура состояния
 * ========================================================================== */

typedef struct {
    /* ---- 1. НАСТРОЙКИ ОТОБРАЖЕНИЯ (из ui_config.json) ---- */

    /* Цвета */
    uint32_t colorCyan;
    uint32_t colorOrange;
    uint32_t colorRed;
    uint32_t colorGreen;
    uint32_t colorBlue;
    uint32_t colorYellow;
    uint32_t colorStale;      /* не свежие данные */

    /* Пороги цвета */
    float    fuelRedThreshold;
    float    fuelYellowThreshold;
    float    fuelCriticalThreshold;
    float    usefulTankLiters;
    float    battLowThreshold;
    float    battHighThreshold;
    int8_t   tempCold;
    int8_t   tempNormal;
    int8_t   tempWarm;
    int8_t   tempHot;
    uint8_t  speedLow;
    uint8_t  speedMidLow;
    uint8_t  speedMidHigh;
    uint8_t  speedHighLow;
    uint8_t  speedHighHigh;
    uint8_t  speedVHighLow;
    uint8_t  speedVHighHigh;
    uint16_t rpmBlueMax;
    uint16_t rpmCyanMax;
    uint16_t rpmYellowMax;
    uint8_t  lphBlueMax;
    uint8_t  lphCyanMax;
    uint8_t  lphYellowMax;

    /* Диапазоны шкал */
    int   fuelMin,   fuelMax,   fuelStep;
    int   rangeMin,  rangeMax,  rangeStep;
    float battMin,   battMax,   battStep;
    int   tempMin,   tempMax,   tempStep;
    int   speedMin,  speedMax,  speedStep;
    int   rpmMin,    rpmMax,    rpmStep;
    int   tripMMin,  tripMMax,  tripMStep;
    int   lphMin,    lphMax;
    float lphStep;

    /* ---- 2. ТЕКУЩИЕ ЗНАЧЕНИЯ ---- */

    /* От шлюза (src_id=0) */
    bool     validSpeed;
    int      speedValue;        /* км/ч */

    bool     validRpm;
    int      rpmValue;

    bool     validTemp;
    int      tempValue;         /* °C ОЖ */

    bool     validOutsideTemp;
    int      outsideTempValue;  /* °C за бортом */

    bool     validBatt;
    float    batValue;          /* В */

    bool     validMaf;
    float    mafValue;          /* г/с */

    bool     validLph;
    float    lphValue;          /* л/ч */

    bool     validL100;
    float    l100kmValue;       /* л/100км, окно */

    bool     validGear;
    int      gearValue;
    int      gearConfidence;

    /* От мозга (src_id=1) */
    bool     validFuel;
    float    fuelValue;         /* литры в баке */

    bool     validRange;
    int      rangeValue;        /* км */

    /* Калибровка полного бака (флаг из пакета роутера, бит 36). */
    bool     validCalibActive;
    bool     calibActive;

    bool     validOdo;
    uint32_t odoKm;

    bool     validDriveMode;
    uint8_t  driveMode;

    bool     validStyle;
    uint8_t  drivingStyle;

    bool     validVolume;
    uint8_t  volume;

    bool     validAmbient;
    uint8_t  ambientLightPct;

    /* Монотонные счётчики (всегда есть) */
    uint64_t fuelConsumedMl;
    uint64_t distanceM;

    /* Служебное */
    uint8_t  flags;             /* флаги потока шлюза */
    uint32_t uptimeSec;         /* uptime источника */
    uint8_t  srcId;
    bool     dataStale;         /* данные не свежие (нет пакетов > 3 сек) */

    /* ---- 3. ФЛАГИ ИЗМЕНЕНИЙ ---- */
    bool mafDirty;
    bool speedDirty;
    bool rpmDirty;
    bool tempDirty;
    bool batDirty;
    bool lphDirty;
    bool fuelDirty;
    bool rangeDirty;
    bool odoDirty;

    /* ---- 4. ЗАДЕЛ (не используется сейчас) ---- */
    hud_trip_stats_t    tripStats;
    hud_day_stats_t     dayStats;
    hud_refuel_record_t lastRefuel;
    hud_drive_cycle_t   driveCycle;

    float    fuelPrice;
    float    fuelCalibrationFactor;
    uint8_t  fuelCalibFlags;
    uint32_t initialOdoKm;
    float    initialFuel;
    bool     calibrationNeeded;

    uint16_t tripAutoStopTimeout;
    uint16_t sleepTimeout;
} hud_state_t;

/* ============================================================================
 * API
 * ========================================================================== */

/** Заполнить структуру дефолтами (без обращения к карте). */
void hud_state_defaults(hud_state_t *st);

/** Отметить все значения как невалидные (данных ещё не было). */
void hud_state_clear_values(hud_state_t *st);

/* ---- Цвета по значению ----
 * Первая проверка в каждой: если dataStale — вернуть colorStale.
 * Это общее правило для всех шкал.
 */
uint32_t hud_color_speed(const hud_state_t *st);
uint32_t hud_color_rpm(const hud_state_t *st);
uint32_t hud_color_temp(const hud_state_t *st);
uint32_t hud_color_batt(const hud_state_t *st);
uint32_t hud_color_fuel(const hud_state_t *st);
uint32_t hud_color_lph(const hud_state_t *st);

#ifdef __cplusplus
}
#endif
