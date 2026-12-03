/*
 * wifi_manager — Wi-Fi клиент для Fiona-HUD.
 *
 * ESP32-P4 не имеет своего Wi-Fi: весь стек уходит в сопроцессор C6
 * через esp_hosted (SDIO). С точки зрения кода это обычный esp_wifi API,
 * транспорт подменяется прозрачно (esp_wifi_remote).
 *
 * Задача компонента — не UI, а надёжное состояние:
 *   - подключение/переподключение к заданной сети;
 *   - честный статус (подключено/нет/IP/RSSI/счётчик обрывов);
 *   - никаких «залипаний» в состоянии «подключено», если связи нет.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_wifi_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_STATE_OFF = 0,      /* не инициализирован */
    WIFI_STATE_STARTING,     /* стек поднимается (C6 по SDIO) */
    WIFI_STATE_CONNECTING,   /* идёт попытка подключения */
    WIFI_STATE_CONNECTED,    /* есть IP */
    WIFI_STATE_DISCONNECTED, /* связь потеряна, переподключаемся */
    WIFI_STATE_FAILED,       /* сдались после N попыток */
} wifi_state_t;

/** Инициализация стека. Блокирующая: внутри инициализируется esp_hosted. */
esp_err_t wifi_manager_init(void);

/**
 * Подключиться к сети. Блокирующая, с таймаутом.
 * auto_reconnect = true: при потере связи переподключаться в фоне
 *   бесконечно, с интервалом 10 сек (сеть данных — Fiona-net).
 * auto_reconnect = false: при потере НЕ восстанавливать (сети времени:
 *   домашняя/хотспот). Пропала — вызывающий код вернётся в рабочую сеть.
 */
esp_err_t wifi_manager_connect(const char *ssid, const char *password, uint32_t timeout_ms);

esp_err_t wifi_manager_connect_ex(const char *ssid, const char *password,
                                  uint32_t timeout_ms, bool auto_reconnect);

/**
 * Запустить станцию, не подключаясь к сети (нужно для сканирования).
 */
esp_err_t wifi_manager_start_sta(void);

/**
 * Полный скан ОДИН раз: список сетей с уровнями сигнала.
 * Именно так и надо: скан на каждую сеть отдельно перезапускает станцию
 * и C6 отбивает запросы кодом ESP_ERR_WIFI_STATE.
 * Возвращает true, если скан удался (даже если сетей нет).
 */
bool wifi_manager_scan_all(wifi_ap_record_t *out, uint16_t max, uint16_t *count);

/**
 * Есть ли сеть в эфире. Блокирующее сканирование.
 * Сканировать только когда НЕ подключены: скан мешает связи.
 */
bool wifi_manager_scan_find(const char *ssid);

/** SSID, к которому РЕАЛЬНО подключены (C6 мог сам вернуться к прошлой сети). */
const char *wifi_manager_get_connected_ssid(void);

/** Отключиться от текущей сети и не переподключаться. */
esp_err_t wifi_manager_disconnect(void);

/** Текущее состояние. */
wifi_state_t wifi_manager_get_state(void);

/** Человекочитаемое имя состояния (для лога и экрана). */
const char *wifi_manager_state_name(void);

/** Имя произвольного состояния — для логов переходов. */
const char *wifi_manager_state_name_of(wifi_state_t st);

/** IP-адрес или "0.0.0.0". Копия, а не указатель на внутренний буфер. */
void wifi_manager_get_ip(char *out, size_t out_len);

/** Текущий SSID (пустая строка, если не подключались). Копия, не указатель. */
void wifi_manager_get_ssid(char *out, size_t out_len);

/** Уровень сигнала в dBm (0, если не подключены). */
int8_t wifi_manager_get_rssi(void);

/** Сколько раз связь терялась с момента старта. */
uint32_t wifi_manager_get_disconnect_count(void);

#ifdef __cplusplus
}
#endif
