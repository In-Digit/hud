/*
 * refuel_flow — виртуальная канистра. См. refuel_flow.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "refuel_flow.h"

#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "udp_cmd.h"

static const char *TAG = "REFUEL_FLOW";

#define NVS_NS  "hud"
#define NVS_KEY "refuel_flow"

typedef struct {
    float canister_l;    /* 0..20 */
    bool  pending;       /* ждём чек (заняли из канистры) */
    float taken_l;       /* сколько заняли (для расчёта при чеке) */
} flow_state_t;

static flow_state_t s_st;
static SemaphoreHandle_t s_mutex = NULL;

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, NVS_KEY, &s_st, sizeof(s_st));
        nvs_commit(h);
        nvs_close(h);
    }
}

esp_err_t refuel_flow_init(void)
{
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) return ESP_ERR_NO_MEM;
    }

    memset(&s_st, 0, sizeof(s_st));
    s_st.canister_l = REFUEL_CANISTER_L;

    nvs_handle_t h;
    size_t len = sizeof(s_st);
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        flow_state_t tmp;
        if (nvs_get_blob(h, NVS_KEY, &tmp, &len) == ESP_OK &&
            len == sizeof(tmp)) {
            s_st = tmp;
        }
        nvs_close(h);
    }

    /* Санитайзер всегда. */
    if (s_st.canister_l < 0.0f || s_st.canister_l > REFUEL_CANISTER_L) {
        s_st.canister_l = REFUEL_CANISTER_L;
    }
    if (s_st.taken_l < 0.0f || s_st.taken_l > REFUEL_CANISTER_L) {
        s_st.taken_l = 0.0f;
    }

    ESP_LOGI(TAG, "канистра=%.1f л, ожидание чека=%s",
             s_st.canister_l, s_st.pending ? "ДА" : "нет");
    return ESP_OK;
}

float refuel_flow_canister_l(void)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    float v = s_st.canister_l;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return v;
}

bool refuel_flow_is_pending(void)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool v = s_st.pending;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return v;
}

esp_err_t refuel_flow_take_from_canister(void)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);

    if (s_st.pending) {
        if (s_mutex) xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "уже ждём чек — повторно занимать нельзя");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_st.canister_l < 1.0f) {
        if (s_mutex) xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "канистра пуста (%.1f л) — нужен ручной ввод",
                 s_st.canister_l);
        return ESP_ERR_INVALID_STATE;
    }

    float take = s_st.canister_l;
    s_st.canister_l = 0.0f;
    s_st.pending    = true;
    s_st.taken_l    = take;
    save();
    if (s_mutex) xSemaphoreGive(s_mutex);

    /* Роутеру: дозаправка на занятое количество. */
    esp_err_t err = udp_cmd_refuel(take, false, 0, 0.0f);
    ESP_LOGI(TAG, "заняли %.1f л из канистры -> роутеру (pending)", take);
    return err;
}

esp_err_t refuel_flow_on_receipt(float liters, float current_fuel_l)
{
    if (liters <= 0.0f) return ESP_ERR_INVALID_ARG;

    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);

    bool  was_pending = s_st.pending;
    float taken       = s_st.taken_l;

    if (!was_pending) {
        /* Чек без заёма: обычная дозаправка. Канистра уже полная. */
        s_st.canister_l = REFUEL_CANISTER_L;
        save();
        if (s_mutex) xSemaphoreGive(s_mutex);

        esp_err_t err = udp_cmd_refuel(liters, false, 0, 0.0f);
        ESP_LOGI(TAG, "чек %.2f л без заёма -> обычная дозаправка", liters);
        return err;
    }

    /* ---- Был заём: закрываем ---- */
    s_st.pending  = false;
    s_st.taken_l  = 0.0f;
    s_st.canister_l = REFUEL_CANISTER_L;   /* восполнена */

    esp_err_t err;
    if (liters >= taken) {
        /* Залили больше, чем заняли: разницу — в бак. */
        float extra = liters - taken;
        err = udp_cmd_refuel(extra, false, 0, 0.0f);
        ESP_LOGI(TAG, "чек %.2f л: канистра восполнена, в бак +%.2f л",
                 liters, extra);
    } else {
        /* Залили меньше, чем заняли: поправить бак вниз.
         * init = текущий_бак - (заняли - чек) */
        float need_down = taken - liters;
        float target = current_fuel_l - need_down;
        if (target < 0.0f) target = 0.0f;
        err = udp_cmd_tank_init(target);
        ESP_LOGI(TAG, "чек %.2f л < занятых %.2f: бак инициализирую в %.1f л "
                      "(было %.1f, минус %.1f)",
                 liters, taken, target, current_fuel_l, need_down);
    }

    save();
    if (s_mutex) xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t refuel_flow_on_manual(float liters, bool is_full, bool is_init,
                                uint32_t odo_miles)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);

    /* Ручной ввод закрывает ожидание: человек сказал правду. */
    bool was_pending = s_st.pending;
    float taken = s_st.taken_l;

    s_st.pending    = false;
    s_st.taken_l    = 0.0f;
    s_st.canister_l = REFUEL_CANISTER_L;   /* канистра снова полная */
    save();
    if (s_mutex) xSemaphoreGive(s_mutex);

    /* ВАЖНО: одометр передаём в РОУТЕР — он владелец. Раньше он терялся:
     * шторка вводила мили, но refuel_flow_on_manual их не принимала,
     * и одометр никогда не обновлялся (бит 34 оставался сентинелом). */
    esp_err_t err;
    if (is_init) {
        /* init ставит бак точно; одометр (если задан) — отдельной командой. */
        err = udp_cmd_tank_init(liters);
        if (odo_miles > 0) {
            udp_cmd_refuel(0.0f, false, odo_miles, 0.0f);
        }
    } else {
        err = udp_cmd_refuel(liters, is_full, odo_miles, 0.0f);
    }

    if (was_pending) {
        ESP_LOGI(TAG, "ручной ввод закрыл ожидание чека (занято было %.1f л), "
                      "канистра восполнена", taken);
    } else {
        ESP_LOGI(TAG, "ручной ввод: %.1f л (full=%d init=%d)",
                 liters, (int)is_full, (int)is_init);
    }
    return err;
}

void refuel_flow_reset(void)
{
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    memset(&s_st, 0, sizeof(s_st));
    s_st.canister_l = REFUEL_CANISTER_L;
    save();
    if (s_mutex) xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "состояние сброшено");
}
