/*
 * sound_events — реализация. См. sound_events.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sound_events.h"

#include "esp_log.h"
#include "sound.h"
#include "drive_state.h"

static const char *TAG = "EVSND";

/* Предыдущие состояния — для срабатывания по фронту. */
static bool s_prev_engine = false;
static bool s_prev_batt   = false;
static bool s_prev_temp   = false;
static bool s_prev_fuel_low  = false;
static bool s_prev_fuel_crit = false;
static bool s_prev_fine1  = false;
static bool s_prev_fine2  = false;
static bool s_prev_hw     = false;
static uint8_t s_prev_mode = 1;

void sound_events_init(void)
{
    s_prev_engine = false;
    s_prev_batt = s_prev_temp = false;
    s_prev_fuel_low = s_prev_fuel_crit = false;
    s_prev_fine1 = s_prev_fine2 = false;
    s_prev_hw = false;
    s_prev_mode = 1;
    ESP_LOGI(TAG, "логика звуковых событий инициализирована");
}

void sound_events_update(int rpm, int speed, int temp, float batt, float fuel)
{
    bool engine = (rpm > ENGINE_RPM_MIN);

    /* ---- Мотор заглушили: сбрасываем фронты, чтобы после запуска
     * снова сказать про текущие проблемы. ---- */
    if (!engine) {
        if (s_prev_engine) {
            s_prev_batt = s_prev_temp = false;
            s_prev_fuel_low = s_prev_fuel_crit = false;
            s_prev_fine1 = s_prev_fine2 = false;
            s_prev_hw = false;
            s_prev_mode = 1;
        }
        s_prev_engine = false;
        return;   /* все звуки только при работающем моторе */
    }
    s_prev_engine = true;

    /* ================= АВАРИИ (важные) ================= */

    bool batt_low = (batt < ALARM_BATT_IN);
    if (batt_low && !s_prev_batt) {
        ESP_LOGW(TAG, "звук 01: батарея %.1f В", batt);
        sound_play(SND_BATT_LOW, true);
    }
    s_prev_batt = batt_low;

    bool temp_high = (temp > ALARM_TEMP_IN);
    if (temp_high && !s_prev_temp) {
        ESP_LOGW(TAG, "звук 20: перегрев %d °C", temp);
        sound_play(SND_TEMP_HIGH, true);
    }
    s_prev_temp = temp_high;

    /* Топливо: два порога — «мало» и «критично». */
    bool fuel_low  = (fuel <= 15.0f);
    bool fuel_crit = (fuel <= ALARM_FUEL_IN);

    if (fuel_low && !s_prev_fuel_low) {
        ESP_LOGI(TAG, "звук 22: мало топлива %.0f л", fuel);
        sound_play(SND_FUEL_LOW, true);
    }
    s_prev_fuel_low = fuel_low;

    if (fuel_crit && !s_prev_fuel_crit) {
        ESP_LOGW(TAG, "звук 23: критично %.0f л", fuel);
        sound_play(SND_FUEL_CRITICAL, true);
    }
    s_prev_fuel_crit = fuel_crit;

    /* ================= УВЕДОМЛЕНИЯ ================= */

    /* Штраф: пересечение 35 и 55 ВВЕРХ. Однократно. */
    bool fine1 = (speed >= SPEED_FINE_1);
    bool fine2 = (speed >= SPEED_FINE_2);

    if (fine1 && !s_prev_fine1) {
        ESP_LOGI(TAG, "звук 21: превысил %d", SPEED_FINE_1);
        sound_play(SND_SPEED_FINE, true);
    }
    s_prev_fine1 = fine1;

    if (fine2 && !s_prev_fine2) {
        ESP_LOGI(TAG, "звук 21: превысил %d", SPEED_FINE_2);
        sound_play(SND_SPEED_FINE, true);
    }
    s_prev_fine2 = fine2;

    /* Магистраль: 100+ с удержанием 120 сек. */
    bool hw = drive_state_is_highway_speed();
    if (hw && !s_prev_hw) {
        ESP_LOGI(TAG, "звук 24: круто летим");
        sound_play(SND_HIGHWAY_FAST, false);
    }
    s_prev_hw = hw;

    /* Смена режима — своим звуком. Только если режим считаем мы сами
     * (если мозг активен, он хозяин, и звук даёт он же своим событием). */
    if (!drive_state_brain_active()) {
        uint8_t mode = drive_state_get_mode();
        if (mode != s_prev_mode) {
            if (mode == 3) {
                ESP_LOGI(TAG, "звук 27: выехали на трассу");
                sound_play(SND_MODE_HIGHWAY, false);
            } else if (mode == 2) {
                ESP_LOGI(TAG, "звук 26: попали в пробку");
                sound_play(SND_MODE_JAM, false);
            } else {
                ESP_LOGI(TAG, "звук 25: городской режим");
                sound_play(SND_MODE_CITY, false);
            }
            s_prev_mode = mode;
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  События связи                                                            */
/* ------------------------------------------------------------------------- */

void sound_events_link_ok(void)
{
    ESP_LOGI(TAG, "звук 34: подключение к системе");
    sound_play(SND_LINK_OK, false);
}

void sound_events_link_lost(void)
{
    ESP_LOGI(TAG, "звук 37: связь потеряна");
    sound_play(SND_LINK_LOST, true);
}

void sound_events_net_on(void)
{
    ESP_LOGI(TAG, "звук 30: интернет подключён");
    sound_play(SND_NET_ON, false);
}

void sound_events_net_off(void)
{
    ESP_LOGI(TAG, "звук 31: отключился от интернета");
    sound_play(SND_NET_OFF, false);
}

void sound_events_ftp_on(void)
{
    ESP_LOGI(TAG, "звук 32: файловый сервер запущен");
    sound_play(SND_FTP_ON, false);
}

void sound_events_ftp_off(void)
{
    ESP_LOGI(TAG, "звук 33: файловый сервер остановлен");
    sound_play(SND_FTP_OFF, false);
}
