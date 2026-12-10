/*
 * udp_cmd — отправка команд роутеру по UDP (пакет 0xBB).
 *
 * ЗАЧЕМ: HTTP до роутера не заработал, а UDP — родной двусторонний канал,
 * для которого шина и закладывалась. Команды идут на broadcast :5000,
 * роутер ловит их на своём RX-сокете.
 *
 * ФОРМАТ 0xBB (в стиле пакета 0xAA):
 *   [0]     0xBB          магия команды
 *   [1]     src = 0x02    отправитель HUD
 *   [2]     dst = 0x00    получатель ESP
 *   [3]     seq           0..255, растёт на каждый пакет
 *   [4]     cmd           код команды
 *   [5..]   payload       данные (LE, по возрастанию полей)
 *
 * КОМАНДЫ:
 *   0x01 REFUEL — заправка:
 *        [5..6]  liters × 100   (u16, до 655 л)
 *        [7]     flags          (бит 0 = полный бак)
 *        [8..11] odo_miles      (u32)
 *        [12..13] price × 100   (u16, 0 = неизвестна)
 *        итого 14 байт
 *
 *   0x02 TIRE_CALIB — масштаб резины:
 *        [5..6]  speed_hud      (u16)
 *        [7..8]  speed_gps      (u16)
 *        итого 9 байт
 *
 * Пакет идёт на broadcast 255.255.255.255:5000 — роутер в той же сети
 * его получит. Ответа нет: UDP не гарантирует доставку. Подтверждение —
 * только через пакет 0xAA (роутер сам пришлёт новое fuel_in_tank).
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

#define UDP_CMD_PORT        5000
#define UDP_CMD_MAGIC       0xBB
#define UDP_CMD_SRC_HUD     0x02
#define UDP_CMD_DST_ESP     0x00

/* Коды команд. */
#define UDP_CMD_REFUEL      0x01
#define UDP_CMD_TIRE_CALIB  0x02

/**
 * Инициализация: создать сокет и дать команду broadcast.
 * Вызывать один раз при старте (после поднятия сети — но сокет
 * можно создать и раньше: он не требует сети).
 */
esp_err_t udp_cmd_init(void);

/**
 * Отправить событие заправки роутеру.
 * @param liters    литры (дробные, уйдут как ×100)
 * @param is_full   полный бак?
 * @param odo_miles одометр в милях (0 = не введён)
 * @param price     цена ₽/л (0 = неизвестна)
 */
esp_err_t udp_cmd_refuel(float liters, bool is_full,
                         uint32_t odo_miles, float price);

/**
 * Отправить калибровку масштаба резины.
 * @param speed_hud скорость по HUD
 * @param speed_gps скорость по GPS
 */
esp_err_t udp_cmd_tire_calib(uint16_t speed_hud, uint16_t speed_gps);

/** Сколько пакетов отправлено (для диагностики). */
uint32_t udp_cmd_get_sent_count(void);

#ifdef __cplusplus
}
#endif
