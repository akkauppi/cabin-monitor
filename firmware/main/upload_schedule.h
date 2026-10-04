#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t attempt_at_ms;
    bool wake_on_records;
} cabin_upload_schedule_t;

typedef struct {
    bool success, progress, acknowledged;
    uint32_t pending_records;
    unsigned interval_seconds, backoff_seconds, retry_after_seconds;
    unsigned http_status, jitter_ms;
} cabin_upload_result_t;

/* Monotonic deadlines only. New durable records may wake an idle, successfully
 * drained uploader, but never bypass a retry, backlog delay or Retry-After. */
bool cabin_upload_due(const cabin_upload_schedule_t *, uint64_t now_ms,
                      bool storage_ready, uint32_t pending_records);
void cabin_upload_reschedule(cabin_upload_schedule_t *, uint64_t now_ms,
                             const cabin_upload_result_t *);
