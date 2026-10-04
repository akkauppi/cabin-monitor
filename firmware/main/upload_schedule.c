#include "upload_schedule.h"

bool cabin_upload_due(const cabin_upload_schedule_t *s, uint64_t now,
                      bool storage_ready, uint32_t pending_records) {
    return now >= s->attempt_at_ms ||
        (s->wake_on_records && storage_ready && pending_records > 0);
}

void cabin_upload_reschedule(cabin_upload_schedule_t *s, uint64_t now,
                             const cabin_upload_result_t *r) {
    unsigned delay = r->success ?
        ((r->progress && r->pending_records) ? 2 : r->interval_seconds) : r->backoff_seconds;
    if (r->success && !r->acknowledged && delay > 30) delay = 30;
    bool unauthorized = r->http_status == 401 || r->http_status == 403;
    if (unauthorized) delay = 600;
    if (r->retry_after_seconds > delay) delay = r->retry_after_seconds;
    s->attempt_at_ms = now + (uint64_t)delay * 1000 + r->jitter_ms;
    s->wake_on_records = r->success && r->acknowledged && !r->pending_records &&
        !unauthorized && !r->retry_after_seconds;
}
