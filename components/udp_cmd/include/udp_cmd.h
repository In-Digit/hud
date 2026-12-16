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
 *        [7]     flags          (бит 0 = полный бак, бит 1 = init)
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
 * Установить бак РОВНО в liters (инициализация, не «полный бак»).
 * Используется «виртуальной канистрой»: поправить бак на известное значение.
 */
/**
 * Инициализация бака: поставить РОВНО liters.
 * @param odo_miles одометр в милях (0 = не менять). Роутер сам переведёт
 *                  в километры и запомнит репер.
 */
esp_err_t udp_cmd_tank_init(float liters, uint32_t odo_miles);

/**
 * Отправить калибровку масштаба резины.
 * @param speed_hud скорость по HUD
 * @param speed_gps скорость по GPS
 */
esp_err_t udp_cmd_tire_calib(uint16_t speed_hud, uint16_t speed_gps);

/** Сколько пакетов отправлено (для диагностики). */
uint32_t udp_cmd_get_sent_count(void);

/**
 * Проверка «есть ли сеть» — регистрируется извне (main), чтобы компонент
 * не зависел от wifi_manager. Без неё считаем, что сети нет (безопасно).
 * @return true если есть рабочий IP и можно слать broadcast
 */
typedef bool (*udp_cmd_net_check_t)(void);
void udp_cmd_set_net_check(udp_cmd_net_check_t cb);

/** Готова ли сеть (через зарегистрированную проверку). */
bool udp_cmd_net_ready(void);

/**
 * Отправить отложенную команду, если сеть появилась.
 * Вызывать периодически (из тикера приборки).
 * @return true если что-то отправили
 */
bool udp_cmd_flush_pending(void);

/** Есть ли неотправленная команда в очереди. */
bool udp_cmd_has_pending(void);

#ifdef __cplusplus
}
#endif
