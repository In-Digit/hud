/*
 * sound_events — логика звуковых событий.
 *
 * Независима от котов: просто смотрит на состояние машины и решает,
 * что сказать. Совпадение по смыслу с котами — не связь по коду.
 *
 * Правила:
 *   - ВСЕ звуки, кроме BOOT, только при работающем моторе;
 *   - каждое событие — по фронту: вошли в состояние, сказали один раз;
 *   - аварии приоритетнее обычных уведомлений.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Номера звуков. */
#define SND_BOOT            0
#define SND_BATT_LOW        1
#define SND_TEMP_HIGH       20
#define SND_SPEED_FINE      21
#define SND_FUEL_LOW        22
#define SND_FUEL_CRITICAL   23
#define SND_HIGHWAY_FAST    24
#define SND_MODE_CITY       25
#define SND_MODE_JAM        26
#define SND_MODE_HIGHWAY    27
#define SND_NET_ON          30
#define SND_NET_OFF         31
#define SND_FTP_ON          32
#define SND_FTP_OFF         33
#define SND_LINK_OK         34
#define SND_LINK_LOST       37

/* Пороги для звука «штраф»: пересечение вверх. */
#define SPEED_FINE_1        35
#define SPEED_FINE_2        55

/** Инициализация (сброс состояний). */
void sound_events_init(void);

/**
 * Обновить по данным. Вызывать при каждом свежем пакете.
 * rpm, speed, temp, batt, fuel — из потока шлюза.
 */
void sound_events_update(int rpm, int speed, int temp, float batt, float fuel);

/** События связи и действий — вызываются извне по факту. */
void sound_events_link_ok(void);
void sound_events_link_lost(void);
void sound_events_net_on(void);
void sound_events_net_off(void);
void sound_events_ftp_on(void);
void sound_events_ftp_off(void);

#ifdef __cplusplus
}
#endif
