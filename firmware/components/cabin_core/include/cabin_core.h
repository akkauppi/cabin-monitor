#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CABIN_MAX_SENSORS 5
#define CABIN_MISSING_T 1u
#define CABIN_MISSING_RH 2u
#define CABIN_MISSING_P 4u
#define CABIN_MISSING_BAT 8u
#define CABIN_SUSPECT 16u
#define CABIN_MISSING_SEQUENCE 128u
#define CABIN_MISSING_ID 512u
#define CABIN_MISSING_TX 256u
#define CABIN_SEQUENCE_AMBIGUOUS 64u
#define CABIN_COVERAGE_LOSS 32u
/* Null numeric fields are represented as NAN inside the firmware only. */
typedef struct {
    char sensor_id[13];
    double temperature_c, humidity_pct, pressure_pa, battery_mv, tx_power_dbm;
    int8_t rssi_dbm;
    uint16_t sequence, quality_flags;
} cabin_reading_t;
typedef struct {
    uint32_t count;
    double sum, min, max;
} cabin_stat_t;
typedef struct {
    uint64_t start_ms, end_ms, last_measurement_ms, last_packet_ms;
    uint32_t measurement_count;
    cabin_stat_t temperature, humidity;
    cabin_reading_t latest;
    uint16_t quality_flags;
    bool packet_seen;
} cabin_window_t;
typedef struct {
    bool seen, valid_seen;
    uint64_t last_packet_ms, last_valid_ms;
    uint16_t previous_sequence;
    cabin_reading_t latest;
    uint16_t recent_sequence[16];
    uint64_t recent_time[16];
    uint8_t recent_count, recent_head;
} cabin_sensor_t;
bool cabin_decode_rawv2(const uint8_t *payload, size_t length, int8_t rssi, cabin_reading_t *out);
bool cabin_decode_ad(const uint8_t *ad, size_t length, int8_t rssi, cabin_reading_t *out);
void cabin_window_reset(cabin_window_t *window, uint64_t start_ms);
/* Returns true only for a new valid measurement. Duplicate packets update packet age only. */
bool cabin_observe(cabin_sensor_t *sensor, cabin_window_t *window, const cabin_reading_t *reading,
                   uint64_t now_ms);
