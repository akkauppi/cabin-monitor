#include "upload_schedule.h"
#include <assert.h>
#include <stdio.h>

static cabin_upload_result_t delivered(unsigned interval) {
    return (cabin_upload_result_t){.success=true, .progress=true, .acknowledged=true,
        .interval_seconds=interval, .backoff_seconds=10, .http_status=200};
}

static void day_without_phase_drift(unsigned interval) {
    cabin_upload_schedule_t schedule = {0};
    cabin_upload_result_t result = delivered(interval);
    result.jitter_ms = 999;
    /* The first upload finishes eight seconds after a completed window.
     * Collection keeps its independent fixed cadence while HTTP takes a
     * varying 5–17 seconds. Previously each duration accumulated as delay. */
    cabin_upload_reschedule(&schedule, 8000, &result);
    uint64_t previous_observation = 0;
    for (unsigned n = 1; n <= 86400 / interval; ++n) {
        uint64_t close = (uint64_t)n * interval * 1000;
        assert(!cabin_upload_due(&schedule, close - 200, true, 0));
        /* A volatile or unreadable record cannot wake the uploader. */
        assert(!cabin_upload_due(&schedule, close + 200, false, 4));
        assert(!cabin_upload_due(&schedule, close + 200, true, 0));
        assert(cabin_upload_due(&schedule, close + 200, true, 4));
        uint64_t received = close + 200 + 5000 + (n % 5) * 3000;
        assert(received - close <= 17200);
        assert(received - previous_observation < (uint64_t)(interval + 30) * 1000);
        previous_observation = close;
        cabin_upload_reschedule(&schedule, received, &result);
    }
}

static void retry_and_backlog_deadlines(void) {
    cabin_upload_schedule_t schedule;
    cabin_upload_result_t result = delivered(300);
    const uint64_t now = 100000;
    result.success = false;
    result.http_status = 503;
    result.jitter_ms = 500;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 10499, true, 4));
    assert(cabin_upload_due(&schedule, now + 10500, true, 4));
    result.retry_after_seconds = 900;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 900499, true, 8));
    assert(cabin_upload_due(&schedule, now + 900500, true, 8));
    for (unsigned status = 401; status <= 403; status += 2) {
        result.http_status = status;
        result.retry_after_seconds = 0;
        result.jitter_ms = 0;
        cabin_upload_reschedule(&schedule, now, &result);
        assert(!cabin_upload_due(&schedule, now + 599999, true, 4));
        assert(cabin_upload_due(&schedule, now + 600000, true, 4));
    }
    result = delivered(300);
    result.pending_records = 16;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 1999, true, 20));
    assert(cabin_upload_due(&schedule, now + 2000, true, 20));
    result.progress = false;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 299999, true, 20));
    assert(cabin_upload_due(&schedule, now + 300000, true, 20));
    /* Retry-After on an otherwise successful response is also binding. */
    result = delivered(300);
    result.retry_after_seconds = 600;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 599999, true, 4));
    assert(cabin_upload_due(&schedule, now + 600000, true, 4));
    result = delivered(300);
    result.acknowledged = false;
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 29999, true, 4));
    assert(cabin_upload_due(&schedule, now + 30000, true, 4));
    result = delivered(300);
    cabin_upload_reschedule(&schedule, now, &result);
    assert(!cabin_upload_due(&schedule, now + 299999, true, 0));
    assert(cabin_upload_due(&schedule, now + 300000, true, 0));
}

int main(void) {
    day_without_phase_drift(60);
    day_without_phase_drift(300);
    retry_and_backlog_deadlines();
    puts("PASS upload schedule: 24h at both cadences, durable-record wakeup, retry/auth/Retry-After, backlog and startup deadlines");
}
