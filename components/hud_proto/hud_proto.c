/*
 * hud_proto — реализация. См. hud_proto.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "hud_proto.h"

#include <string.h>

typedef enum {
    FT_U8 = 0,
    FT_I8,
    FT_U16,
    FT_U32,
    FT_U64,
    FT_F32,
} ftype_t;

typedef struct {
    uint8_t bit;
    uint8_t size;
    ftype_t type;
} field_desc_t;

/* Карта потока шлюза (src 0x00) — см. udp_core.h в esp-router2. */
static const field_desc_t s_gw_fields[] = {
    { 0, 2, FT_U16},  /* rpm            */
    { 1, 1, FT_U8 },  /* speed          */
    { 2, 1, FT_U8 },  /* coolant (+40)  */
    { 3, 1, FT_U8 },  /* voltage (x10)  */
    { 4, 1, FT_U8 },  /* gear           */
    { 5, 1, FT_U8 },  /* gear_conf      */
    { 6, 1, FT_I8 },  /* temp_cabin     */
    { 7, 1, FT_U8 },  /* flags          */
    { 8, 1, FT_U8 },  /* hum_cabin      */
    { 9, 1, FT_I8 },  /* temp_outside   */
    {10, 2, FT_U16},  /* maf (x100)     */
    {11, 4, FT_U32},  /* timestamp      */
    {12, 1, FT_U8 },  /* hum_outside    */
    {13, 1, FT_I8 },  /* temp_glass     */
    {14, 1, FT_U8 },  /* condensation   */
    {15, 1, FT_U8 },  /* fuel_rate_lph  */
    {16, 1, FT_U8 },  /* l100_window    */
    {17, 1, FT_U8 },  /* l100_avg       */
    {32, 8, FT_U64},  /* fuel_consumed  */
    {33, 8, FT_U64},  /* distance_m     */
    {34, 4, FT_U32},  /* odo_km         */
    {35, 2, FT_U16},  /* fuel_in_tank (×0.1 л) */
    {36, 1, FT_U8 },  /* calib_active    */
};

/* Карта потока мозга (src 0x01) — см. STREAM_MAP в core/protocol.py. */
static const field_desc_t s_br_fields[] = {
    { 0, 2, FT_U16},  /* rpm            */
    { 1, 1, FT_U8 },  /* speed          */
    { 2, 1, FT_U8 },  /* coolant (+40)  */
    { 3, 1, FT_U8 },  /* voltage (x10)  */
    { 4, 1, FT_U8 },  /* fuel           */
    { 5, 2, FT_U16},  /* range_km       */
    { 6, 4, FT_U32},  /* odo_km         */
    { 7, 1, FT_U8 },  /* flags          */
    { 8, 1, FT_U8 },  /* drive_mode     */
    { 9, 1, FT_U8 },  /* driving_style  */
    {10, 2, FT_U16},  /* maf (x100)     */
    {11, 4, FT_U32},  /* timestamp      */
    {12, 1, FT_U8 },  /* nav_arrow      */
    {13, 4, FT_F32},  /* cabin_temp     */
    {14, 4, FT_F32},  /* humidity       */
    {15, 4, FT_F32},  /* ntc_outside    */
    {16, 4, FT_F32},  /* ntc_feet       */
    {17, 4, FT_F32},  /* ntc_outlet     */
    {18, 1, FT_U8 },  /* flow_angle     */
    {19, 1, FT_U8 },  /* temp_angle     */
    {20, 4, FT_F32},  /* target_temp    */
    {21, 1, FT_U8 },  /* heater_pwm     */
    {22, 1, FT_U8 },  /* auto_mode      */
    {23, 1, FT_U8 },  /* preset         */
    {24, 1, FT_U8 },  /* inlet_relay    */
    {25, 4, FT_F32},  /* fuel_price     */
    {26, 4, FT_U32},  /* trip_distance  */
    {27, 4, FT_F32},  /* trip_fuel      */
    {28, 1, FT_U8 },  /* volume         */
    {29, 1, FT_U8 },  /* display_mode   */
    {30, 1, FT_U8 },  /* ambient_light  */
    {31, 1, FT_U8 },  /* current_gear   */
    {32, 8, FT_U64},  /* fuel_consumed  */
    {33, 8, FT_U64},  /* distance_m     */
};

/* ------------------------------------------------------------------------- */
/*  Чтение little-endian                                                     */
/* ------------------------------------------------------------------------- */

static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

static float rd_f32(const uint8_t *p)
{
    float f;
    memcpy(&f, p, sizeof(f));
    return f;
}

/* ------------------------------------------------------------------------- */
/*  Применение поля к структуре                                              */
/* ------------------------------------------------------------------------- */

static void apply_gateway(hud_telemetry_t *t, uint8_t bit, const uint8_t *p)
{
    switch (bit) {
    case 0: {
        uint16_t v = rd_u16(p);
        if (v != HUD_SENTINEL_U16) { t->rpm = v; t->valid_rpm = true; }
        else t->valid_rpm = false;
        break;
    }
    case 1: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->speed_kmh = v; t->valid_speed = true; }
        else t->valid_speed = false;
        break;
    }
    case 2: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->coolant_c = (int8_t)((int)v - 40); t->valid_coolant = true; }
        else t->valid_coolant = false;
        break;
    }
    case 3: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->voltage_v = v / 10.0f; t->valid_voltage = true; }
        else t->valid_voltage = false;
        break;
    }
    case 4: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->gear = v; t->valid_gear = true; }
        else t->valid_gear = false;
        break;
    }
    case 5: {
        uint8_t v = p[0];
        t->gear_confidence = (v != HUD_SENTINEL_U8) ? v : 0;
        break;
    }
    case 6: {
        int8_t v = (int8_t)p[0];
        if (v != HUD_SENTINEL_I8) { t->temp_cabin_c = v; t->valid_temp_cabin = true; }
        else t->valid_temp_cabin = false;
        break;
    }
    case 7:
        t->flags = p[0];
        break;
    case 8: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->hum_cabin_pct = v; t->valid_hum_cabin = true; }
        else t->valid_hum_cabin = false;
        break;
    }
    case 9: {
        int8_t v = (int8_t)p[0];
        if (v != HUD_SENTINEL_I8) { t->temp_outside_c = v; t->valid_temp_outside = true; }
        else t->valid_temp_outside = false;
        break;
    }
    case 10: {
        uint16_t v = rd_u16(p);
        if (v != HUD_SENTINEL_U16) { t->maf_gs = v / 100.0f; t->valid_maf = true; }
        else t->valid_maf = false;
        break;
    }
    case 11:
        t->timestamp = rd_u32(p);
        break;
    case 12: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->hum_outside_pct = v; t->valid_hum_outside = true; }
        else t->valid_hum_outside = false;
        break;
    }
    case 13: {
        int8_t v = (int8_t)p[0];
        if (v != HUD_SENTINEL_I8) { t->temp_glass_c = v; t->valid_temp_glass = true; }
        else t->valid_temp_glass = false;
        break;
    }
    case 14: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->condensation = (v == 1); t->valid_condensation = true; }
        else t->valid_condensation = false;
        break;
    }
    case 15: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->fuel_rate_lph = v / 5.0f; t->valid_fuel_rate = true; }
        else t->valid_fuel_rate = false;
        break;
    }
    case 16: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->fuel_l100_window = v / 5.0f; t->valid_fuel_l100_window = true; }
        else t->valid_fuel_l100_window = false;
        break;
    }
    case 17: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->fuel_l100_avg = v / 5.0f; t->valid_fuel_l100_avg = true; }
        else t->valid_fuel_l100_avg = false;
        break;
    }
    case 32:
        t->fuel_consumed_ml = rd_u64(p);
        break;
    case 33:
        t->distance_m = rd_u64(p);
        break;
    case 34: {
        uint32_t v = rd_u32(p);
        if (v != 0xFFFFFFFFu) { t->odo_km = v; t->valid_odo_km = true; }
        else t->valid_odo_km = false;
        break;
    }
    case 35: {
        uint16_t v = rd_u16(p);
        if (v != HUD_SENTINEL_U16) { t->fuel_in_tank_l = v / 10.0f; t->valid_fuel_in_tank = true; }
        else t->valid_fuel_in_tank = false;
        break;
    }
    case 36: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->calib_active = (v != 0); t->valid_calib_active = true; }
        else t->valid_calib_active = false;
        break;
    }

        break;
    default:
        break;
    }
}

static void apply_brain(hud_telemetry_t *t, uint8_t bit, const uint8_t *p)
{
    switch (bit) {
    case 0: {
        uint16_t v = rd_u16(p);
        t->rpm = v; t->valid_rpm = true;
        break;
    }
    case 1:
        t->speed_kmh = p[0]; t->valid_speed = true;
        break;
    case 2:
        t->coolant_c = (int8_t)((int)p[0] - 40); t->valid_coolant = true;
        break;
    case 3:
        t->voltage_v = p[0] / 10.0f; t->valid_voltage = true;
        break;
    case 4:
        t->fuel_liters = (float)p[0]; t->valid_fuel_level = true;
        break;
    case 5:
        t->range_km = rd_u16(p); t->valid_range_km = true;
        break;
    case 6:
        t->odo_km = rd_u32(p); t->valid_odo_km = true;
        break;
    case 7:
        t->flags = p[0];
        break;
    case 8:
        t->drive_mode = p[0]; t->valid_drive_mode = true;
        break;
    case 9:
        t->driving_style = p[0]; t->valid_driving_style = true;
        break;
    case 10:
        t->maf_gs = rd_u16(p) / 100.0f; t->valid_maf = true;
        break;
    case 11:
        t->timestamp = rd_u32(p);
        break;
    case 28:
        t->volume = p[0]; t->valid_volume = true;
        break;
    case 29:
        t->display_mode = p[0]; t->valid_display_mode = true;
        break;
    case 30:
        t->ambient_light_pct = p[0]; t->valid_ambient_light = true;
        break;
    case 31:
        t->gear = p[0]; t->valid_gear = true;
        break;
    case 32:
        t->fuel_consumed_ml = rd_u64(p);
        break;
    case 33:
        t->distance_m = rd_u64(p);
        break;
    case 34: {
        uint32_t v = rd_u32(p);
        if (v != 0xFFFFFFFFu) { t->odo_km = v; t->valid_odo_km = true; }
        else t->valid_odo_km = false;
        break;
    }
    case 35: {
        uint16_t v = rd_u16(p);
        if (v != HUD_SENTINEL_U16) { t->fuel_in_tank_l = v / 10.0f; t->valid_fuel_in_tank = true; }
        else t->valid_fuel_in_tank = false;
        break;
    }
    case 36: {
        uint8_t v = p[0];
        if (v != HUD_SENTINEL_U8) { t->calib_active = (v != 0); t->valid_calib_active = true; }
        else t->valid_calib_active = false;
        break;
    }

        break;
    default:
        break;  /* климат/навигация/цены пока не нужны HUD */
    }
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

void hud_telemetry_reset(hud_telemetry_t *t)
{
    if (t) {
        memset(t, 0, sizeof(*t));
    }
}

const char *hud_parse_result_name(hud_parse_result_t r)
{
    switch (r) {
    case HUD_PARSE_OK:          return "ok";
    case HUD_PARSE_NOT_MAGIC:   return "not-magic";
    case HUD_PARSE_TOO_SHORT:   return "too-short";
    case HUD_PARSE_BAD_MASK:    return "bad-mask";
    case HUD_PARSE_TRUNCATED:   return "truncated";
    case HUD_PARSE_UNKNOWN_SRC: return "unknown-src";
    default:                    return "?";
    }
}

const char *hud_proto_src_name(uint8_t src_id)
{
    switch (src_id) {
    case HUD_PROTO_SRC_GATEWAY: return "gateway";
    case HUD_PROTO_SRC_BRAIN:   return "brain";
    default:                    return "other";
    }
}

hud_parse_result_t hud_proto_parse(const uint8_t *data, int len, hud_telemetry_t *out)
{
    if (data == NULL || out == NULL) {
        return HUD_PARSE_TOO_SHORT;
    }
    if (len < 5) {
        return HUD_PARSE_TOO_SHORT;
    }
    if (data[0] != HUD_PROTO_MAGIC) {
        return HUD_PARSE_NOT_MAGIC;
    }

    const uint8_t src    = data[1];
    const uint8_t seq    = data[3];
    const uint8_t masklen = data[4];

    if (masklen == 0 || masklen > HUD_PROTO_MASK_MAX) {
        return HUD_PARSE_BAD_MASK;
    }
    if (len < 5 + masklen) {
        return HUD_PARSE_TOO_SHORT;
    }

    const field_desc_t *fields;
    size_t nfields;
    bool is_gateway;

    if (src == HUD_PROTO_SRC_GATEWAY) {
        fields = s_gw_fields;
        nfields = sizeof(s_gw_fields) / sizeof(s_gw_fields[0]);
        is_gateway = true;
    } else if (src == HUD_PROTO_SRC_BRAIN) {
        fields = s_br_fields;
        nfields = sizeof(s_br_fields) / sizeof(s_br_fields[0]);
        is_gateway = false;
    } else {
        return HUD_PARSE_UNKNOWN_SRC;
    }

    const uint8_t *mask = &data[5];
    int pos = 5 + masklen;

    out->src_id = src;
    out->seq    = seq;

    /* Поля идут строго по возрастанию битов; таблицы уже отсортированы. */
    for (size_t i = 0; i < nfields; i++) {
        const uint8_t bit = fields[i].bit;
        const uint8_t byte_idx = bit / 8;
        const uint8_t bit_mask = (uint8_t)(1u << (bit % 8));

        if (byte_idx >= masklen) {
            continue;
        }
        if ((mask[byte_idx] & bit_mask) == 0) {
            continue;  /* поля нет в этом пакете */
        }
        if (pos + fields[i].size > len) {
            return HUD_PARSE_TRUNCATED;
        }

        if (is_gateway) {
            apply_gateway(out, bit, &data[pos]);
        } else {
            apply_brain(out, bit, &data[pos]);
        }
        pos += fields[i].size;
    }

    return HUD_PARSE_OK;
}
