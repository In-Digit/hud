/*
 * hud_state — реализация. См. hud_state.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "hud_state.h"

#include <string.h>

void hud_state_defaults(hud_state_t *st)
{
    if (st == NULL) {
        return;
    }
    memset(st, 0, sizeof(*st));

    /* ---- Цвета ---- */
    st->colorCyan   = HUD_COLOR_CYAN;
    st->colorOrange = HUD_COLOR_ORANGE;
    st->colorRed    = HUD_COLOR_RED;
    st->colorGreen  = HUD_COLOR_GREEN;
    st->colorBlue   = HUD_COLOR_BLUE;
    st->colorYellow = HUD_COLOR_YELLOW;
    st->colorStale  = HUD_COLOR_STALE;

    /* ---- Пороги ---- */
    st->fuelYellowThreshold   = HUD_FUEL_YELLOW_THRESHOLD;
    st->fuelRedThreshold      = HUD_FUEL_RED_THRESHOLD;
    st->fuelCriticalThreshold = HUD_FUEL_CRITICAL_THRESHOLD;
    st->usefulTankLiters      = HUD_USEFUL_TANK_LITERS;

    st->battLowThreshold  = HUD_BATT_LOW_THRESHOLD;
    st->battHighThreshold = HUD_BATT_HIGH_THRESHOLD;

    st->tempCold   = HUD_TEMP_COLD;
    st->tempNormal = HUD_TEMP_NORMAL;
    st->tempWarm   = HUD_TEMP_WARM;
    st->tempHot    = HUD_TEMP_HOT;

    st->speedLow       = HUD_SPEED_LOW;
    st->speedMidLow    = HUD_SPEED_MID_LOW;
    st->speedMidHigh   = HUD_SPEED_MID_HIGH;
    st->speedHighLow   = HUD_SPEED_HIGH_LOW;
    st->speedHighHigh  = HUD_SPEED_HIGH_HIGH;
    st->speedVHighLow  = HUD_SPEED_VHIGH_LOW;
    st->speedVHighHigh = HUD_SPEED_VHIGH_HIGH;

    st->rpmBlueMax   = HUD_RPM_BLUE_MAX;
    st->rpmCyanMax   = HUD_RPM_CYAN_MAX;
    st->rpmYellowMax = HUD_RPM_YELLOW_MAX;

    st->lphBlueMax   = HUD_LPH_BLUE_MAX;
    st->lphCyanMax   = HUD_LPH_CYAN_MAX;
    st->lphYellowMax = HUD_LPH_YELLOW_MAX;

    /* ---- Диапазоны шкал ---- */
    st->fuelMin = HUD_FUEL_MIN;   st->fuelMax = HUD_FUEL_MAX;   st->fuelStep = HUD_FUEL_STEP;
    st->rangeMin = HUD_RANGE_MIN; st->rangeMax = HUD_RANGE_MAX; st->rangeStep = HUD_RANGE_STEP;
    st->battMin = HUD_BATT_MIN;   st->battMax = HUD_BATT_MAX;   st->battStep = HUD_BATT_STEP;
    st->tempMin = HUD_TEMP_MIN;   st->tempMax = HUD_TEMP_MAX;   st->tempStep = HUD_TEMP_STEP;
    st->speedMin = HUD_SPEED_MIN; st->speedMax = HUD_SPEED_MAX; st->speedStep = HUD_SPEED_STEP;
    st->rpmMin = HUD_RPM_MIN;     st->rpmMax = HUD_RPM_MAX;     st->rpmStep = HUD_RPM_STEP;
    st->tripMMin = HUD_TRIPM_MIN; st->tripMMax = HUD_TRIPM_MAX; st->tripMStep = HUD_TRIPM_STEP;
    st->lphMin = HUD_LPH_MIN;     st->lphMax = HUD_LPH_MAX;     st->lphStep = HUD_LPH_STEP;

    /* ---- Прочее ---- */
    st->tripAutoStopTimeout = 60;
    st->sleepTimeout = 15;
    st->fuelCalibrationFactor = 1.0f;

    st->dataStale = true;   /* данных ещё не было */
}

void hud_state_clear_values(hud_state_t *st)
{
    if (st == NULL) {
        return;
    }
    st->validSpeed = st->validRpm = st->validTemp = st->validBatt = false;
    st->validMaf = st->validLph = st->validL100 = st->validGear = false;
    st->validFuel = st->validRange = st->validOdo = false;
    st->validDriveMode = st->validStyle = st->validVolume = st->validAmbient = false;
    st->dataStale = true;
}

/* ============================================================================
 * Цвета по значению
 *
 * Правило общее: данные не свежие -> серый, пороги не считаются.
 * Дальше — ровно логика дашборда, без изменений.
 * ========================================================================== */

uint32_t hud_color_speed(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validSpeed) return st->colorStale;

    int s = st->speedValue;
    if (s >= 0 && s <= st->speedLow) return st->colorBlue;
    if ((s >= st->speedMidLow && s <= st->speedMidHigh) ||
        (s >= st->speedHighLow && s <= st->speedHighHigh)) {
        return st->colorOrange;
    }
    if (s >= st->speedVHighLow && s <= st->speedVHighHigh) return st->colorYellow;
    if (s > st->speedVHighHigh) return st->colorRed;
    return st->colorCyan;
}

uint32_t hud_color_rpm(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validRpm) return st->colorStale;

    int r = st->rpmValue;
    if (r <= st->rpmBlueMax)   return st->colorBlue;
    if (r <= st->rpmCyanMax)   return st->colorCyan;
    if (r <= st->rpmYellowMax) return st->colorYellow;
    return st->colorRed;
}

uint32_t hud_color_temp(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validTemp) return st->colorStale;

    int t = st->tempValue;
    if (t < st->tempCold)    return st->colorBlue;
    if (t <= st->tempNormal) return st->colorGreen;
    if (t <= st->tempWarm)   return st->colorCyan;
    if (t <= st->tempHot)    return st->colorYellow;
    return st->colorRed;
}

uint32_t hud_color_batt(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validBatt) return st->colorStale;

    if (st->batValue < st->battLowThreshold || st->batValue > st->battHighThreshold) {
        return st->colorRed;
    }
    return st->colorGreen;
}

uint32_t hud_color_fuel(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validFuel) return st->colorStale;

    if (st->fuelValue < st->fuelRedThreshold)    return st->colorRed;
    if (st->fuelValue < st->fuelYellowThreshold) return st->colorYellow;
    return st->colorGreen;
}

uint32_t hud_color_lph(const hud_state_t *st)
{
    if (st == NULL) return HUD_COLOR_STALE;
    if (st->dataStale || !st->validLph) return st->colorStale;

    float v = st->lphValue;
    if (v <= st->lphBlueMax)   return st->colorBlue;
    if (v <= st->lphCyanMax)   return st->colorCyan;
    if (v <= st->lphYellowMax) return st->colorYellow;
    return st->colorRed;
}
