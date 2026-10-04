#pragma once
#include "config.h"
#include "cJSON.h"
#include "cabin_record.h"
cJSON *cabin_wire_record(const cabin_record_t *record);
char *cabin_wire_envelope(const cabin_config_t *config, const char *boot_id, uint64_t uptime_ms,
                          unsigned queue_depth, int64_t oldest_queued_at, const cabin_record_t *records, unsigned count);
