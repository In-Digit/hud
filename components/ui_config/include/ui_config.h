/*
 * ui_config — чтение и запись ui_config.json на SD-карте.
 *
 * Зачем: пороги цветов и диапазоны шкал должны правиться без перепрошивки.
 * Файл живёт на карте по пути /sdcard/ui_config.json.
 *
 * Поведение:
 *   - файл есть и валиден -> читаем, заполняем структуру;
 *   - файла нет -> структура остаётся на дефолтах из кода,
 *     и мы СОЗДАЁМ файл с этими дефолтами (чтобы было что править);
 *   - файл битый -> работаем на дефолтах, в лог предупреждение,
 *     файл НЕ перезаписываем (чтобы не потерять правки пользователя).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "hud_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UI_CONFIG_PATH "/sdcard/ui_config.json"

/**
 * Загрузить настройки в структуру.
 *
 * @param st          Структура состояния (должна быть заполнена дефолтами).
 * @param create_if_missing  Создать файл с дефолтами, если его нет.
 * @return ESP_OK, если настройки загружены ИЗ ФАЙЛА.
 *         ESP_ERR_NOT_FOUND, если файла нет (структура на дефолтах).
 *         Иначе — ошибка чтения/парсинга.
 */
esp_err_t ui_config_load(hud_state_t *st, bool create_if_missing);

/** Записать текущие настройки из структуры в файл. */
esp_err_t ui_config_save(const hud_state_t *st);

#ifdef __cplusplus
}
#endif
