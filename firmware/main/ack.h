#pragma once
#include "cabin_record.h"
#include <stdbool.h>
#include <stdint.h>

#define CABIN_ACK_MAX_RECORDS 10u
typedef struct {
    uint16_t acknowledged, quarantined;
    uint32_t reasons[CABIN_ACK_MAX_RECORDS];
    bool retry, quota;
} cabin_ack_t;

/* Pure bounded parser. False leaves out cleared: no removal is authorized.
 * True permits only explicit matching acknowledgement/recognized quarantine
 * masks. Contradictory, missing and unknown outcomes always remain queued. */
bool cabin_ack_parse(const char *json, const cabin_record_t *records,
                     unsigned count, cabin_ack_t *out);
