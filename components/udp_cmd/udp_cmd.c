/*
 * udp_cmd — отправка команд роутеру по UDP (0xBB). См. udp_cmd.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "udp_cmd.h"

#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"

static const char *TAG = "UDP_CMD";

static int s_sock = -1;
static uint8_t s_seq = 0;
static uint32_t s_sent = 0;
static SemaphoreHandle_t s_mutex = NULL;

esp_err_t udp_cmd_init(void)
{
    if (s_sock >= 0) {
        return ESP_OK;   /* уже готов */
    }
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "socket: errno=%d", errno);
        return ESP_FAIL;
    }

    int opt = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    ESP_LOGI(TAG, "готов отправлять команды на :%d", UDP_CMD_PORT);
    return ESP_OK;
}

/* Общая отправка готового буфера. */
static esp_err_t send_packet(uint8_t *buf, size_t len)
{
    if (s_sock < 0) {
        esp_err_t e = udp_cmd_init();
        if (e != ESP_OK) {
            return e;
        }
    }

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(UDP_CMD_PORT);
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    int sent = sendto(s_sock, buf, len, 0,
                      (struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0) {
        ESP_LOGW(TAG, "sendto: errno=%d", errno);
        if (s_mutex) xSemaphoreGive(s_mutex);
        return ESP_FAIL;
    }

    s_sent++;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t udp_cmd_refuel(float liters, bool is_full,
                         uint32_t odo_miles, float price)
{
    uint8_t buf[14];
    size_t pos = 0;

    buf[pos++] = UDP_CMD_MAGIC;
    buf[pos++] = UDP_CMD_SRC_HUD;
    buf[pos++] = UDP_CMD_DST_ESP;
    buf[pos++] = s_seq++;
    buf[pos++] = UDP_CMD_REFUEL;

    /* литры × 100, u16 LE */
    uint16_t lit100 = (uint16_t)(liters * 100.0f + 0.5f);
    buf[pos++] = (uint8_t)(lit100 & 0xFF);
    buf[pos++] = (uint8_t)((lit100 >> 8) & 0xFF);

    /* флаги: бит 0 = полный бак */
    buf[pos++] = is_full ? 0x01 : 0x00;

    /* одометр, u32 LE */
    buf[pos++] = (uint8_t)(odo_miles & 0xFF);
    buf[pos++] = (uint8_t)((odo_miles >> 8) & 0xFF);
    buf[pos++] = (uint8_t)((odo_miles >> 16) & 0xFF);
    buf[pos++] = (uint8_t)((odo_miles >> 24) & 0xFF);

    /* цена × 100, u16 LE */
    uint16_t price100 = (uint16_t)(price * 100.0f + 0.5f);
    buf[pos++] = (uint8_t)(price100 & 0xFF);
    buf[pos++] = (uint8_t)((price100 >> 8) & 0xFF);

    esp_err_t err = send_packet(buf, pos);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "REFUEL отправлен: %.2f л, full=%d, odo=%lu миль, цена %.2f",
                 liters, (int)is_full, (unsigned long)odo_miles, price);
    } else {
        ESP_LOGW(TAG, "REFUEL не отправлен: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t udp_cmd_tire_calib(uint16_t speed_hud, uint16_t speed_gps)
{
    uint8_t buf[9];
    size_t pos = 0;

    buf[pos++] = UDP_CMD_MAGIC;
    buf[pos++] = UDP_CMD_SRC_HUD;
    buf[pos++] = UDP_CMD_DST_ESP;
    buf[pos++] = s_seq++;
    buf[pos++] = UDP_CMD_TIRE_CALIB;

    buf[pos++] = (uint8_t)(speed_hud & 0xFF);
    buf[pos++] = (uint8_t)((speed_hud >> 8) & 0xFF);
    buf[pos++] = (uint8_t)(speed_gps & 0xFF);
    buf[pos++] = (uint8_t)((speed_gps >> 8) & 0xFF);

    esp_err_t err = send_packet(buf, pos);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "TIRE_CALIB отправлен: hud=%u gps=%u",
                 (unsigned)speed_hud, (unsigned)speed_gps);
    } else {
        ESP_LOGW(TAG, "TIRE_CALIB не отправлен: %s", esp_err_to_name(err));
    }
    return err;
}

uint32_t udp_cmd_get_sent_count(void)
{
    return s_sent;
}
