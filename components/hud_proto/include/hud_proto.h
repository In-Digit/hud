/*
 * hud_proto — разбор пакета 0xAA Fiona-net.
 *
 * В эфире ДВА разных потока с одинаковым magic 0xAA и разными картами полей:
 *   src_id = 0x00 (шлюз ESP)  — сырьё от OBD, маска всегда полная,
 *                               "нет данных" кодируется сентинелами;
 *   src_id = 0x01 (мозг PC)   — интерпретация (топливо, одометр, режимы),
 *                               маска частичная.
 * Различать ТОЛЬКО по src_id. Парсить по magic — получить мусор.
 *
 * Формат пакета:
 *   [0]     0xAA
 *   [1]     src_id
 *   [2]     dst_id
 *   [3]     seq
 *   [4]     mask_len (обычно 8)
 *   [5..]   маска, mask_len байт, LE побитово
 *   [..]    данные: поля в порядке возрастания битов, каждое LE
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUD_PROTO_MAGIC        0xAA
#define HUD_PROTO_SRC_GATEWAY  0x00
#define HUD_PROTO_SRC_BRAIN    0x01
#define HUD_PROTO_MASK_MAX     8
#define HUD_PROTO_PKT_MAX      128

/* Сентинелы "нет данных" (поток шлюза). */
#define HUD_SENTINEL_U8        0xFF
#define HUD_SENTINEL_U16       0xFFFF
#define HUD_SENTINEL_I8        ((int8_t)-128)

/* Флаги потока шлюза (бит 7). */
#define HUD_FLAG_ENGINE_RUNNING 0x01
#define HUD_FLAG_ELM_CONNECTED  0x02
#define HUD_FLAG_ECU_RESPONSIVE 0x04
#define HUD_FLAG_EMULATION      0x08
#define HUD_FLAG_ELM_STALE      0x10

/**
 * Разобранная телеметрия.
 *
 * valid_* = false означает "в этом пакете поля не было" (сентинел или
 * отсутствующий бит маски). Значение при этом НЕ трогается — остаётся
 * последним известным. Потребитель сам решает, показывать его или прочерк.
 */
typedef struct {
    /* --- Сырьё (поток шлюза) --- */
    bool     valid_rpm;
    uint16_t rpm;

    bool     valid_speed;
    uint8_t  speed_kmh;

    bool     valid_coolant;
    int8_t   coolant_c;

    bool     valid_voltage;
    float    voltage_v;

    bool     valid_maf;
    float    maf_gs;

    bool     valid_gear;
    uint8_t  gear;
    uint8_t  gear_confidence;

    /* --- Расход --- */
    bool     valid_fuel_rate;
    float    fuel_rate_lph;

    bool     valid_fuel_l100_window;
    float    fuel_l100_window;

    bool     valid_fuel_l100_avg;
    float    fuel_l100_avg;

    /* --- Монотонные счётчики (всегда есть) --- */
    uint64_t fuel_consumed_ml;
    uint64_t distance_m;

    /* --- Климат/датчики --- */
    bool     valid_temp_cabin;
    int8_t   temp_cabin_c;

    bool     valid_hum_cabin;
    uint8_t  hum_cabin_pct;

    bool     valid_temp_outside;
    int8_t   temp_outside_c;

    bool     valid_hum_outside;
    uint8_t  hum_outside_pct;

    bool     valid_temp_glass;
    int8_t   temp_glass_c;

    bool     valid_condensation;
    bool     condensation;

    /* --- Интерпретация (поток мозга) --- */
    bool     valid_fuel_level;
    float    fuel_liters;

    bool     valid_range_km;
    uint16_t range_km;

    bool     valid_odo_km;
    uint32_t odo_km;

    /* --- От шлюза (биты 34/35/36) --- */
    bool     valid_fuel_in_tank;
    float    fuel_in_tank_l;    /* остаток в баке, л (×0.1) */

    bool     valid_calib_active;
    bool     calib_active;      /* идёт калибровка полного бака */

    bool     valid_drive_mode;
    uint8_t  drive_mode;

    bool     valid_driving_style;
    uint8_t  driving_style;

    bool     valid_volume;
    uint8_t  volume;

    bool     valid_display_mode;
    uint8_t  display_mode;

    bool     valid_ambient_light;
    uint8_t  ambient_light_pct;

    /* --- Служебное --- */
    uint8_t  flags;          /* поток шлюза */
    uint32_t timestamp;      /* uptime шлюза, сек */
    uint8_t  src_id;
    uint8_t  seq;
} hud_telemetry_t;

/** Результат разбора. */
typedef enum {
    HUD_PARSE_OK = 0,
    HUD_PARSE_NOT_MAGIC,    /* не 0xAA */
    HUD_PARSE_TOO_SHORT,    /* короче заголовка/маски */
    HUD_PARSE_BAD_MASK,     /* mask_len вне 1..8 */
    HUD_PARSE_TRUNCATED,    /* данных меньше, чем обещает маска */
    HUD_PARSE_UNKNOWN_SRC,  /* src_id не шлюз и не мозг */
} hud_parse_result_t;

/** Обнулить структуру. */
void hud_telemetry_reset(hud_telemetry_t *t);

/**
 * Разобрать пакет. Поля, которых нет, помечаются valid_*=false,
 * но прежние значения не затираются — вызывающий может обновлять
 * структуру инкрементально.
 */
hud_parse_result_t hud_proto_parse(const uint8_t *data, int len, hud_telemetry_t *out);

/** Человекочитаемое имя результата (для лога). */
const char *hud_parse_result_name(hud_parse_result_t r);

/** Имя источника по src_id. */
const char *hud_proto_src_name(uint8_t src_id);

#ifdef __cplusplus
}
#endif
