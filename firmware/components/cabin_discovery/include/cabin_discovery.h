#pragma once
#include "cabin_core.h"
#define CABIN_DISCOVERY_LIMIT 16u
#define CABIN_DISCOVERY_SECONDS_MAX 300u
typedef struct {
    char sensor_id[13];
    cabin_sensor_t sensor;
    cabin_window_t window;
    cabin_reading_t packet;
    uint32_t packet_count;
    int8_t rssi_min, rssi_max;
} cabin_candidate_t;
typedef struct {
    uint64_t started_ms, until_ms;
    unsigned count;
    uint32_t overflow;
    cabin_candidate_t candidates[CABIN_DISCOVERY_LIMIT];
} cabin_discovery_t;
/* Caller serializes access. Discovery is explicit, temporary and RAM-only. */
bool cabin_discovery_start(cabin_discovery_t *state, uint64_t now_ms, unsigned seconds);
void cabin_discovery_stop(cabin_discovery_t *state);
bool cabin_discovery_observe(cabin_discovery_t *state, const cabin_reading_t *reading, uint64_t received_ms);
const cabin_candidate_t *cabin_discovery_find(const cabin_discovery_t *state, const char *id);
