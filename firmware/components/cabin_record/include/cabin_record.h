#pragma once
#include "cabin_core.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CABIN_RECORD_BYTES 256u
/* Protocol values: 0 unknown, 1 synchronized, 2 RTC, 3 reconstructed. */
typedef struct {
    char record_id[33], boot_id[33], sensor_id[13];
    cabin_window_t window;
    int64_t wall_start;
    uint8_t clock_quality;
} cabin_record_t;
bool cabin_record_encode(const cabin_record_t *record, uint8_t out[CABIN_RECORD_BYTES]);
bool cabin_record_decode(const uint8_t *bytes, size_t length, cabin_record_t *record);
