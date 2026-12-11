/*
 * ftp_server — минимальный FTP-сервер поверх SD-карты.
 *
 * Взят из проекта dashboard (там работал стабильно). Отличия:
 *   - запускается ТОЛЬКО в сервисном режиме, когда вся фоновая логика
 *     остановлена и карту больше никто не трогает (поэтому блокировки
 *     FAT не нужны — единственный владелец);
 *   - статус возвращается наружу (для отображения на экране).
 *
 * Умеет: USER/PASS (анонимно), SYST, FEAT, PWD/CWD/CDUP, TYPE, PASV,
 * LIST/MLSD, RETR, STOR, MKD, SIZE, MDTM, QUIT. Только PASV.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Константы нужны и в .c (версия из дашборда). */
#define FTP_PORT         21
#define DATA_BUF_SIZE    2048
#define MAX_PATH_LEN     256

#ifdef __cplusplus
extern "C" {
#endif

/** Запустить сервер на порту 21. */
void ftp_server_start(void);

/** Остановить сервер (ждёт завершения задачи). */
void ftp_server_stop(void);

/** Работает ли сервер. */
bool ftp_server_is_running(void);

#ifdef __cplusplus
}
#endif
