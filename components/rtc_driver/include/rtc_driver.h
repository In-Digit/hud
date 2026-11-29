/*
 * rtc_driver — внешние часы RX8025T-UC на общей I2C-шине.
 *
 * Чип стоит на плате рядом с тачем и кодеком, адрес 0x32, батарейка-таблетка.
 * Задача: хранить время между обесточиваниями и говорить, можно ли ему верить.
 *
 * Ключевое отличие от старого драйвера (dashboard): проверяется флаг OSF
 * (Oscillation Stop Flag, бит 5 регистра 0x0E). Если он взведён — значит
 * питание часов пропадало и время недостоверно. Показывать такое время
 * как настоящее нельзя.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Время с внешних часов. */
typedef struct {
    bool valid;   /* false = OSF взведён или поля вне диапазонов */
    int  year;    /* 2000..2099 */
    int  mon;     /* 1..12 */
    int  day;     /* 1..31 */
    int  hour;    /* 0..23 */
    int  min;     /* 0..59 */
    int  sec;     /* 0..59 */
} rtc_time_t;

/** Инициализация: получить шину у BSP, добавить устройство на 0x32. */
esp_err_t rtc_init(void);

/**
 * Прочитать время.
 * out->valid = false, если OSF взведён или данные не проходят валидацию.
 * Возвращает ESP_OK, если обмен с чипом состоялся (независимо от valid).
 */
esp_err_t rtc_read(rtc_time_t *out);

/** Записать время и сбросить флаг OSF (время считается достоверным). */
esp_err_t rtc_write(const rtc_time_t *t);

/** Прочитать флаг OSF напрямую. */
esp_err_t rtc_get_osf(bool *stopped);

/** Сбросить флаг OSF. */
esp_err_t rtc_clear_osf(void);

#ifdef __cplusplus
}
#endif
