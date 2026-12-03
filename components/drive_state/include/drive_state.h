/*
 * drive_state — состояние машины: мотор, аварии, режимы, коты.
 *
 * Здесь считается всё, что зависит от движения:
 *   - работает ли мотор (обороты > 650);
 *   - есть ли активные аварии (красный кот);
 *   - какой режим: трасса / пробка / город (цветной кот).
 *
 * Логика звуков живёт отдельно (sound_events) — она независима,
 * просто смотрит на те же данные. Совпадение по смыслу не означает
 * связь по коду.
 *
 * Все состояния — только при работающем моторе. Заглушен: котов нет,
 * аварий нет, режим не считается. «Животину зря не мучаем».
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Коты — четыре состояния персонажа. */
typedef enum {
    CAT_NONE   = 0xFF,  /* мотор не работает — котов нет */
    CAT_ALARM  = 0,     /* красный: любая авария */
    CAT_NORMAL = 1,     /* зелёный: обычное движение */
    CAT_CITY   = 2,     /* жёлтый: пробка */
    CAT_HIGHWAY = 3,    /* бирюзовый: трасса */
} cat_state_t;

/* Порог «мотор работает». Занижен ниже холостых: при трогании в горку
 * «натяжкой» обороты проседают примерно до этого. */
#define ENGINE_RPM_MIN   650

/* Порог трассы. */
#define HIGHWAY_SPEED    90

/* Пробка: максимум скорости за 10 минут ниже этого. */
#define JAM_SPEED_MAX    50
#define JAM_WINDOW_MS    (10 * 60 * 1000)

/* Гистерезис аварий. */
#define ALARM_TEMP_IN       110
#define ALARM_TEMP_OUT      106
#define ALARM_BATT_IN       10.5f
#define ALARM_BATT_OUT      11.0f
#define ALARM_FUEL_IN       5.0f
#define ALARM_FUEL_OUT      10.0f

/** Инициализация. */
void drive_state_init(void);

/**
 * Обновить по данным. Вызывать при каждом свежем пакете (4 Гц).
 * rpm — обороты, speed — км/ч, temp — ОЖ, batt — напряжение, fuel — литры.
 */
void drive_state_update(int rpm, int speed, int temp, float batt, float fuel);

/**
 * Взять режим от мозга: если он есть, наша логика режимов не крутится.
 * timeout_ms — через сколько считать, что мозг молчит.
 */
void drive_state_set_brain_mode(uint8_t mode);

/** Мозг активен (присылает режим). */
bool drive_state_brain_active(void);

/** Работает ли мотор. */
bool drive_state_engine_running(void);

/** Текущие обороты (последнее значение). */
int drive_state_rpm(void);

/** Текущий кот. */
cat_state_t drive_state_get_cat(void);

/** Есть ли активные аварии. */
bool drive_state_has_alarm(void);

/** Детали аварий (для лога и отладки). */
bool drive_state_alarm_temp(void);
bool drive_state_alarm_batt(void);
bool drive_state_alarm_fuel(void);

/** Текущий режим (1 — норма, 2 — город, 3 — трасса). */
uint8_t drive_state_get_mode(void);

/** Скорость, удерживается ли выше 100 дольше 120 сек (для звука 24). */
bool drive_state_is_highway_speed(void);

#ifdef __cplusplus
}
#endif
