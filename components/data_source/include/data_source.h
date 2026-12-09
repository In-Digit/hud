/*
 * data_source — единый вход телеметрии для HUD.
 *
 * Два режима, ОДИН путь разбора:
 *   UDP    — слушает порт 5000, разбирает пришедшие байты;
 *   SYNTH  — генерирует ТЕ ЖЕ 52 байта пакета шлюза и разбирает их
 *            тем же парсером.
 *
 * Смысл: эмулятор не подсовывает значения в структуру напрямую — он
 * формирует настоящий пакет. Значит парсер проверяется и на столе,
 * и в машине одинаково, а переключение режима не меняет ничего
 * в потребителях.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "hud_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DATA_SOURCE_SYNTH = 0,  /* внутренний генератор (стол, без машины) */
    DATA_SOURCE_UDP,        /* реальный поток Fiona-net :5000         */
} data_source_mode_t;

/** Запуск. Повторный вызов с другим режимом перезапускает источник. */
esp_err_t data_source_start(data_source_mode_t mode);

/** Остановить. */
void data_source_stop(void);

/** Текущий режим. */
data_source_mode_t data_source_get_mode(void);

/**
 * Снимок последней телеметрии.
 * Возвращает false, если данных ещё не было.
 */
bool data_source_get(hud_telemetry_t *out);

/** Сколько пакетов принято/сгенерировано. */
uint32_t data_source_get_packet_count(void);

/** Сколько миллисекунд назад был последний пакет (0 — только что). */
uint32_t data_source_get_age_ms(void);

/** Видели ли хоть раз пакет от мозга (src 0x01). */
bool data_source_brain_seen(void);

/** Возраст последнего пакета мозга, мс; 0xFFFFFFFF — мозга не видели. */
uint32_t data_source_get_brain_age_ms(void);

/** Сколько пакетов не разобралось. */
uint32_t data_source_get_parse_errors(void);

#ifdef __cplusplus
}
#endif
