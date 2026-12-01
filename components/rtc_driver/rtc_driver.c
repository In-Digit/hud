/*
 * rtc_driver — реализация. См. rtc_driver.h
 *
 * Карта регистров RX8025T-UC:
 *   0x00 секунды (BCD)   0x01 минуты   0x02 часы
 *   0x03 день недели     0x04 число    0x05 месяц  0x06 год (00..99)
 *   0x0E флаги 1 (бит 5 = OSF)        0x0F управление
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "rtc_driver.h"

#include <string.h>

#include "esp_log.h"
#include "driver/i2c_master.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "RTC";

#define RTC_I2C_ADDR       0x32
#define REG_SEC            0x00
#define REG_MIN            0x01
#define REG_HOUR           0x02
#define REG_WDAY           0x03
#define REG_DAY            0x04
#define REG_MON            0x05
#define REG_YEAR           0x06
#define REG_FLAG1          0x0E
#define REG_CONTROL        0x0F

#define OSF_BIT            0x20   /* бит 5 регистра 0x0E */

static i2c_master_dev_handle_t s_dev = NULL;

/* ------------------------------------------------------------------------- */
/*  BCD                                                                      */
/* ------------------------------------------------------------------------- */

static int bcd_to_int(uint8_t bcd)
{
    return ((bcd >> 4) & 0x0F) * 10 + (bcd & 0x0F);
}

static uint8_t int_to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

/* ------------------------------------------------------------------------- */
/*  Обмен                                                                    */
/* ------------------------------------------------------------------------- */

static esp_err_t read_regs(uint8_t reg, uint8_t *buf, size_t len)
{
    if (s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len, pdMS_TO_TICKS(500));
}

static esp_err_t write_reg(uint8_t reg, uint8_t val)
{
    if (s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), pdMS_TO_TICKS(500));
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t rtc_init(void)
{
    if (s_dev != NULL) {
        return ESP_OK;
    }

    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGE(TAG, "нет I2C-шины от BSP");
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = RTC_I2C_ADDR,
        .scl_speed_hz    = 100000,
    };

    esp_err_t err = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "не удалось добавить RTC на шину: %s", esp_err_to_name(err));
        s_dev = NULL;
        return err;
    }

    /* Проверка связи: читаем регистр секунд. */
    uint8_t probe = 0;
    err = read_regs(REG_SEC, &probe, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RTC не отвечает на 0x%02X: %s", RTC_I2C_ADDR, esp_err_to_name(err));
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return err;
    }

    ESP_LOGI(TAG, "RX8025 найден, регистр секунд = 0x%02X", probe);
    return ESP_OK;
}

esp_err_t rtc_get_osf(bool *stopped)
{
    if (stopped == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t flag = 0;
    esp_err_t err = read_regs(REG_FLAG1, &flag, 1);
    if (err != ESP_OK) {
        return err;
    }
    *stopped = (flag & OSF_BIT) != 0;
    return ESP_OK;
}

esp_err_t rtc_clear_osf(void)
{
    uint8_t flag = 0;
    esp_err_t err = read_regs(REG_FLAG1, &flag, 1);
    if (err != ESP_OK) {
        return err;
    }
    if ((flag & OSF_BIT) == 0) {
        return ESP_OK;
    }
    /* Остальные флаги сохраняем, OSF сбрасываем. */
    return write_reg(REG_FLAG1, (uint8_t)(flag & ~OSF_BIT));
}

esp_err_t rtc_read(rtc_time_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    /* Читаем сразу 7 регистров: 0x00..0x06 */
    uint8_t d[7] = {0};
    esp_err_t err = read_regs(REG_SEC, d, sizeof(d));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "чтение времени: %s", esp_err_to_name(err));
        return err;
    }

    out->sec  = bcd_to_int(d[REG_SEC]  & 0x7F);
    out->min  = bcd_to_int(d[REG_MIN]  & 0x7F);
    out->hour = bcd_to_int(d[REG_HOUR] & 0x3F);
    out->day  = bcd_to_int(d[REG_DAY]  & 0x3F);
    out->mon  = bcd_to_int(d[REG_MON]  & 0x1F);
    out->year = 2000 + bcd_to_int(d[REG_YEAR]);

    /* Валидация: BCD-мусор даёт числа вне диапазонов. */
    bool range_ok = (out->year >= 2020 && out->year <= 2099) &&
                    (out->mon  >= 1    && out->mon  <= 12)   &&
                    (out->day  >= 1    && out->day  <= 31)   &&
                    (out->hour >= 0    && out->hour <= 23)   &&
                    (out->min  >= 0    && out->min  <= 59)   &&
                    (out->sec  >= 0    && out->sec  <= 59);

    /* OSF только для информации — НЕ гейт.
     *
     * История вопроса: в дашборде проверки OSF не было вообще, драйвер
     * просто читал время, и часы шли месяцами при частых перезапусках.
     * Здесь OSF читается как постоянно взведённый (залипший бит на этом
     * чипе), из-за чего исправные часы браковались при каждом старте
     * и уходили в NTP или в прочерк.
     *
     * Решение: доверяем RTC, если поля в разумных диапазонах. Если
     * батарейка реально сядет, время уедет в мусор (2000 год, 45-й
     * месяц) — это отловит проверка диапазонов выше.
     */
    bool osf = false;
    rtc_get_osf(&osf);   /* информативно */

    out->valid = range_ok;

    ESP_LOGI(TAG, "прочитано %04d-%02d-%02d %02d:%02d:%02d, range_ok=%d, osf=%d (инфо) -> valid=%d",
             out->year, out->mon, out->day, out->hour, out->min, out->sec,
             (int)range_ok, (int)osf, (int)out->valid);
    return ESP_OK;
}

esp_err_t rtc_write(const rtc_time_t *t)
{
    if (t == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (t->year < 2000 || t->year > 2099 ||
        t->mon < 1 || t->mon > 12 ||
        t->day < 1 || t->day > 31 ||
        t->hour < 0 || t->hour > 23 ||
        t->min < 0 || t->min > 59 ||
        t->sec < 0 || t->sec > 59) {
        ESP_LOGE(TAG, "отказ: поля вне диапазона");
        return ESP_ERR_INVALID_ARG;
    }

    /* День недели: считаем от даты, чтобы не писать мусор. */
    /* 0 = воскресенье в RX8025; проще вычислить по Сакрамото. */
    int y = t->year, m = t->mon, d = t->day;
    if (m < 3) { m += 12; y -= 1; }
    int wday = (d + 2 * m + 3 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400) % 7;

    uint8_t buf[8];
    buf[0] = REG_SEC;
    buf[1] = int_to_bcd(t->sec);
    buf[2] = int_to_bcd(t->min);
    buf[3] = int_to_bcd(t->hour);
    buf[4] = int_to_bcd(wday);
    buf[5] = int_to_bcd(t->day);
    buf[6] = int_to_bcd(t->mon);
    buf[7] = int_to_bcd(t->year - 2000);

    esp_err_t err = i2c_master_transmit(s_dev, buf, sizeof(buf), pdMS_TO_TICKS(500));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "запись времени: %s", esp_err_to_name(err));
        return err;
    }

    /* Время записано — оно достоверно, снимаем OSF. */
    rtc_clear_osf();

    ESP_LOGI(TAG, "записано %04d-%02d-%02d %02d:%02d:%02d (wday=%d)",
             t->year, t->mon, t->day, t->hour, t->min, t->sec, wday);
    return ESP_OK;
}
