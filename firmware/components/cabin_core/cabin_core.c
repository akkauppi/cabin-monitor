#include "cabin_core.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
bool cabin_decode_rawv2(const uint8_t *p, size_t length, int8_t rssi, cabin_reading_t *out) {
    if (!p || !out || length != 24 || p[0] != 5)
        return false;
    memset(out, 0, sizeof(*out));
    uint16_t t = be16(p + 1), h = be16(p + 3), pressure = be16(p + 5), power = be16(p + 13);
    out->temperature_c = t == 0x8000 ? NAN : (t & 0x8000 ? (int32_t)t - 65536 : t) * 0.005;
    out->humidity_pct = h == 0xffff ? NAN : h * 0.0025;
    out->pressure_pa = pressure == 0xffff ? NAN : pressure + 50000;
    out->battery_mv = (power >> 5) == 2047 ? NAN : (power >> 5) + 1600;
    out->tx_power_dbm = (power & 31) == 31 ? NAN : (power & 31) * 2 - 40;
    out->rssi_dbm = rssi;
    out->sequence = be16(p + 16);
    if (isnan(out->temperature_c))
        out->quality_flags |= CABIN_MISSING_T;
    if (isnan(out->humidity_pct))
        out->quality_flags |= CABIN_MISSING_RH;
    if (isnan(out->pressure_pa))
        out->quality_flags |= CABIN_MISSING_P;
    if (isnan(out->battery_mv))
        out->quality_flags |= CABIN_MISSING_BAT;
    if (isnan(out->tx_power_dbm))
        out->quality_flags |= CABIN_MISSING_TX;
    if (out->sequence == 65535)
        out->quality_flags |= CABIN_MISSING_SEQUENCE;
    if (out->humidity_pct > 100 || out->temperature_c < -50 || out->temperature_c > 85)
        out->quality_flags |= CABIN_SUSPECT;
    bool missing_id = true;
    for (size_t i = 0; i < 6; ++i) {
        snprintf(out->sensor_id + i * 2, 3, "%02X", p[18 + i]);
        if (p[18 + i] != 255)
            missing_id = false;
    }
    if (missing_id) {
        out->sensor_id[0] = 0;
        out->quality_flags |= CABIN_MISSING_ID;
    }
    return true;
}
bool cabin_decode_ad(const uint8_t *ad, size_t length, int8_t rssi, cabin_reading_t *out) {
    if (!ad || !out)
        return false;
    for (size_t pos = 0; pos < length;) {
        size_t field_len = ad[pos++];
        if (field_len == 0)
            return false;
        if (field_len > length - pos)
            return false;
        if (field_len >= 3 && ad[pos] == 0xff && ad[pos + 1] == 0x99 && ad[pos + 2] == 0x04) {
            if (cabin_decode_rawv2(ad + pos + 3, field_len - 3, rssi, out))
                return true;
        }
        pos += field_len;
    }
    return false;
}
void cabin_window_reset(cabin_window_t *w, uint64_t start_ms) {
    memset(w, 0, sizeof(*w));
    w->start_ms = start_ms;
    w->temperature.min = w->temperature.max = NAN;
    w->humidity.min = w->humidity.max = NAN;
    w->latest.temperature_c = w->latest.humidity_pct = w->latest.pressure_pa = NAN;
    w->latest.battery_mv = w->latest.tx_power_dbm = NAN;
    w->quality_flags = CABIN_MISSING_T | CABIN_MISSING_RH | CABIN_MISSING_P | CABIN_MISSING_BAT;
}
static void add_stat(cabin_stat_t *s, double value) {
    if (!isfinite(value))
        return;
    if (!s->count)
        s->min = s->max = value;
    if (value < s->min)
        s->min = value;
    if (value > s->max)
        s->max = value;
    s->sum += value;
    s->count++;
}
bool cabin_observe(cabin_sensor_t *s, cabin_window_t *w, const cabin_reading_t *r, uint64_t now) {
    if (!r->sensor_id[0] || now < w->start_ms)
        return false;
    s->last_packet_ms = now;
    w->last_packet_ms = now;
    w->packet_seen = true;
    /* Without a sequence, progression cannot be proved: packet contact only. */
    if (r->quality_flags & CABIN_MISSING_SEQUENCE) {
        w->quality_flags |= CABIN_SEQUENCE_AMBIGUOUS;
        return false;
    }
    if (s->seen && s->previous_sequence == r->sequence)
        return false;
    /* Reject short out-of-order repetitions, but permit restart reuse after 30s. */
    for (uint8_t i = 0; i < s->recent_count; ++i) {
        if (s->recent_sequence[i] == r->sequence && now - s->recent_time[i] < 30000)
            return false;
    }
    s->recent_sequence[s->recent_head] = r->sequence;
    s->recent_time[s->recent_head] = now;
    s->recent_head = (s->recent_head + 1) % 16;
    if (s->recent_count < 16)
        ++s->recent_count;
    s->previous_sequence = r->sequence;
    s->seen = true;
    if (!isfinite(r->temperature_c) && !isfinite(r->humidity_pct)) {
        w->quality_flags |= r->quality_flags;
        return false;
    }
    s->latest = *r;
    s->last_valid_ms = now;
    s->valid_seen = true;
    w->latest = *r;
    w->last_measurement_ms = now;
    if (!w->measurement_count)
        w->quality_flags = r->quality_flags;
    else
        w->quality_flags |= r->quality_flags;
    w->measurement_count++;
    add_stat(&w->temperature, r->temperature_c);
    add_stat(&w->humidity, r->humidity_pct);
    return true;
}
