/*
 * refuel_log — журнал заправок на SD-карте.
 *
 * ЗАЧЕМ:
 *   1. ИСТОРИЯ. Что, когда, сколько, по какой цене, на какой АЗС.
 *      На сервере свой журнал есть, но он для других целей.
 *   2. ЗАЩИТА ОТ ДУБЛЕЙ. Номер чека (version) хранится в NVS. Если NVS
 *      обнулится (перепрошивка, сбой) — приложение применит последний чек
 *      повторно и нальёт в бак лишние литры. Журнал на карте переживает
 *      сброс NVS: перед применением чека ищем его номер в журнале.
 *
 * ФОРМАТ (/sdcard/REFUELS.CSV, разделитель ';', как в TRIPS):
 *   # REFUELS v1
 *   version;дата;время;литры;цена;сумма;АЗС;ручной;одометр
 *   например:
 *   42;2026-12-15;14:30:00;45.20;76.58;3461.42;АЗС 10029 - Петергоф;0;150000
 *
 * Ручной ввод из шторки тоже попадает в журнал (ручной=1), version=0 —
 * у ручной заправки нет чека.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define REFUEL_LOG_PATH "/sdcard/REFUELS.CSV"

/** Инициализация (создаёт мьютекс). */
esp_err_t refuel_log_init(void);

/**
 * Записать заправку в журнал (дописать строку).
 * @param version   номер чека (0 — ручной ввод)
 * @param liters    литры
 * @param price     цена за литр, ₽ (0 = неизвестна)
 * @param station   алиас АЗС (может быть "")
 * @param manual    true — ручной ввод, false — чек
 * @param odo_km    одометр, км (0 = неизвестен)
 */
esp_err_t refuel_log_add(int32_t version, float liters, float price,
                         const char *station, bool manual, uint32_t odo_km);

/**
 * Есть ли в журнале запись с таким номером чека.
 * Нужно, чтобы не применить чек дважды после сброса NVS.
 */
bool refuel_log_has_version(int32_t version);

/** Сколько записей в журнале (0 — файла нет или пуст). */
int refuel_log_count(void);

#ifdef __cplusplus
}
#endif
