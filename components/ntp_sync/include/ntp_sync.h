/*
 * ntp_sync — разовая синхронизация времени по SNTP.
 *
 * Нужен только тогда, когда RTC недостоверен (села батарейка или чип
 * обесточивался). В нормальной работе к сети с интернетом не ходим.
 *
 * После успеха время пишется в RTC, чтобы следующий старт был мгновенным.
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

/**
 * Запросить синхронизацию.
 * Блокирующая, ждёт до timeout_ms. При успехе обновляет системное время
 * и записывает его в RTC.
 */
esp_err_t ntp_sync_now(uint32_t timeout_ms);

/** Была ли успешная синхронизация с момента старта. */
bool ntp_sync_done(void);

#ifdef __cplusplus
}
#endif
