#include "cabin_time.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static const char boot_a[] = "0123456789abcdef0123456789abcdef";
static const char boot_b[] = "fedcba9876543210fedcba9876543210";
static const int64_t epoch = INT64_C(1790944496000);

static void codec_examples(void) {
    const uint8_t october[] = {0x56, 0x34, 0x12, 0x02, 5, 0x10, 0x26};
    int64_t utc = 0;
    assert(cabin_rtc_decode(0, october, &utc));
    assert(utc == INT64_C(1790944496));
    assert(cabin_rtc_decode(0x05, october, &utc)); /* Capacitor/CIE preserved. */
    uint8_t encoded[7];
    assert(cabin_rtc_encode(utc, encoded));
    assert(memcmp(october, encoded, sizeof encoded) == 0);
    const uint8_t leap[] = {0x59, 0x59, 0x23, 0x29, 4, 0x02, 0x24};
    assert(cabin_rtc_decode(0, leap, &utc));
    assert(utc == INT64_C(1709251199));
}
static void invalid_calendar(void) {
    const uint8_t valid[] = {0x56, 0x34, 0x12, 0x02, 5, 0x10, 0x26};
    const struct { unsigned index; uint8_t value; } invalid[] = {
        {0, 0x80}, {0, 0x6a}, {0, 0x60}, {1, 0x80}, {1, 0x60},
        {2, 0x24}, {2, 0x80}, {3, 0}, {3, 0x32}, {3, 0x80},
        {4, 7}, {4, 0x80}, {5, 0}, {5, 0x13}, {5, 0x80},
        {6, 0x23}, {6, 0xfa}};
    int64_t utc = 123;
    uint8_t data[7];
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        memcpy(data, valid, sizeof data);
        data[invalid[i].index] = invalid[i].value;
        assert(!cabin_rtc_decode(0, data, &utc));
        assert(utc == 123); /* Invalid data does not return a plausible timestamp. */
    }
    const uint8_t bad_control[] = {0x80, 0x40, 0x20, 0x10, 0x08, 0x02, 0xff};
    for (unsigned i = 0; i < sizeof bad_control; ++i)
        assert(!cabin_rtc_decode(bad_control[i], valid, &utc));
    memcpy(data, valid, sizeof data);
    data[3] = 0x29;
    data[5] = 0x02;
    assert(!cabin_rtc_decode(0, data, &utc)); /* February 29, 2026 */
    data[3] = 0x31;
    data[5] = 0x04;
    assert(!cabin_rtc_decode(0, data, &utc));
    assert(!cabin_rtc_decode(0, NULL, &utc));
    assert(!cabin_rtc_decode(0, valid, NULL));
    assert(!cabin_rtc_encode(CABIN_TIME_MIN_UTC_SECONDS - 1, data));
    assert(!cabin_rtc_encode(CABIN_TIME_MAX_UTC_SECONDS, data));
    assert(!cabin_rtc_encode(INT64_MAX, data));
    assert(!cabin_rtc_encode(INT64_MIN, data));
}
static void calendar_roundtrip(void) {
    /* Every supported UTC date, including all leap days and year boundaries.
     * Does not call mktime/localtime, so host timezone and DST cannot alter UTC. */
    unsigned days = 0;
    for (int64_t utc = CABIN_TIME_MIN_UTC_SECONDS; utc < CABIN_TIME_MAX_UTC_SECONDS;
         utc += 86400) {
        const int64_t offsets[] = {0, 45296, 86399};
        for (unsigned i = 0; i < 3; ++i) {
            uint8_t data[7];
            int64_t decoded;
            assert(cabin_rtc_encode(utc + offsets[i], data));
            assert(cabin_rtc_decode(0, data, &decoded));
            assert(decoded == utc + offsets[i]);
        }
        ++days;
    }
    assert(days == 27759);
}
static void unknown_and_boot_scope(void) {
    cabin_clock_t unknown, other;
    cabin_time_init(&unknown, boot_a);
    cabin_time_init(&other, boot_b);
    int64_t wall = 42, utc;
    cabin_clock_quality_t quality = CABIN_CLOCK_RTC;
    assert(!cabin_time_project(&unknown, 1000, &utc));
    assert(!cabin_time_window(&unknown, &unknown, 0, 300000, &wall, &quality));
    assert(wall == -1 && quality == CABIN_CLOCK_UNKNOWN);
    assert(cabin_time_set_anchor(&other, 120000, epoch, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(!cabin_time_window(&unknown, &other, 0, 300000, &wall, &quality));
    cabin_clock_t invalid;
    cabin_time_init(&invalid, "invalid-short-boot-id");
    assert(!cabin_time_set_anchor(&invalid, 0, epoch, CABIN_CLOCK_SYNCHRONIZED, 1000));
}
static void stable_mapping(void) {
    cabin_clock_t clock;
    cabin_time_init(&clock, boot_a);
    assert(cabin_time_set_anchor(&clock, 1000, epoch, CABIN_CLOCK_RTC, UINT32_MAX));
    int64_t wall, utc;
    cabin_clock_quality_t quality;
    assert(cabin_time_window(&clock, &clock, 1000, 301000, &wall, &quality));
    assert(wall == epoch / 1000 && quality == CABIN_CLOCK_RTC);
    assert(cabin_time_project(&clock, 1001, &utc) && utc == epoch + 1);
    assert(cabin_time_project(&clock, 0, &utc) && utc == epoch - 1000);
    assert(!cabin_time_project(&clock, UINT64_MAX, &utc));
    assert(!cabin_time_window(&clock, &clock, 301000, 1000, &wall, &quality));
    assert(!cabin_time_window(&clock, &clock, 1000, 1000, &wall, &quality));
    assert(!cabin_time_window(&clock, &clock, 0, 300000, &wall, &quality));
}
static void reconstruction_policy(void) {
    cabin_clock_t start, end;
    cabin_time_init(&start, boot_a);
    end = start;
    int64_t wall;
    cabin_clock_quality_t quality;
    assert(cabin_time_set_anchor(&end, 120000, epoch, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    assert(wall == epoch / 1000 - 120 && quality == CABIN_CLOCK_RECONSTRUCTED);
    end.uncertainty_ms = UINT32_MAX;
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    end.uncertainty_ms = CABIN_TIME_MAX_UNCERTAINTY_MS;
    assert(cabin_time_window(&start, &end, 0, 600000, &wall, &quality));
    assert(!cabin_time_window(&start, &end, 0, 600001, &wall, &quality));
    assert(!cabin_time_window(&start, &end, 0, 100000, &wall, &quality));
    end.quality = CABIN_CLOCK_RTC;
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    end.quality = CABIN_CLOCK_SYNCHRONIZED;
    end.generation = 2;
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    assert(start.generation == 0 && start.utc_ms == -1); /* Old snapshot unchanged. */
}
static void corrections_and_sync(void) {
    cabin_clock_t start;
    cabin_time_init(&start, boot_a);
    assert(cabin_time_set_anchor(&start, 0, epoch, CABIN_CLOCK_SYNCHRONIZED, 1000));
    cabin_clock_t end = start;
    int64_t wall;
    cabin_clock_quality_t quality;
    assert(cabin_time_set_anchor(&end, 120000, epoch + 120999, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(end.generation == start.generation && end.monotonic_ms == start.monotonic_ms);
    assert(cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    assert(quality == CABIN_CLOCK_SYNCHRONIZED);
    assert(cabin_time_set_anchor(&end, 120000, epoch + 118999, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(end.generation == start.generation + 1);
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    assert(wall == -1 && quality == CABIN_CLOCK_UNKNOWN);
    assert(cabin_time_window(&end, &end, 300000, 600000, &wall, &quality));
    assert(quality == CABIN_CLOCK_SYNCHRONIZED);
    end = start;
    assert(cabin_time_set_anchor(&end, 120000, epoch + 3600000, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    end = start;
    assert(cabin_time_set_anchor(&end, 120000, epoch + 120000, CABIN_CLOCK_RTC, UINT32_MAX));
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
    assert(!cabin_time_set_anchor(&end, 0, epoch, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(!cabin_time_set_anchor(&end, 300000, -1, CABIN_CLOCK_SYNCHRONIZED, 1000));
    assert(!cabin_time_set_anchor(&end, 300000, epoch, CABIN_CLOCK_RECONSTRUCTED, 1000));
    end = start;
    ++end.utc_ms;
    assert(!cabin_time_window(&start, &end, 0, 300000, &wall, &quality));
}
static void utc_and_dst_boundaries(void) {
    const int64_t boundaries[] = {1774745999, 1792889999, 4102444798};
    for (unsigned i = 0; i < sizeof boundaries / sizeof boundaries[0]; ++i) {
        uint8_t data[7];
        int64_t utc;
        assert(cabin_rtc_encode(boundaries[i] + 1, data));
        assert(cabin_rtc_decode(0, data, &utc));
        assert(utc == boundaries[i] + 1);
        cabin_clock_t clock;
        cabin_time_init(&clock, boot_a);
        assert(cabin_time_set_anchor(&clock, 0, boundaries[i] * 1000, CABIN_CLOCK_RTC, UINT32_MAX));
        assert(cabin_time_project(&clock, 1000, &utc));
        assert(utc == (boundaries[i] + 1) * 1000);
    }
    assert(strcmp(cabin_time_quality_name(CABIN_CLOCK_SYNCHRONIZED), "synchronized") == 0);
    assert(strcmp(cabin_time_quality_name(CABIN_CLOCK_RTC), "rtc") == 0);
    assert(strcmp(cabin_time_quality_name(CABIN_CLOCK_RECONSTRUCTED), "reconstructed") == 0);
    assert(strcmp(cabin_time_quality_name((cabin_clock_quality_t)99), "unknown") == 0);
}
int main(void) {
    codec_examples();
    invalid_calendar();
    calendar_roundtrip();
    unknown_and_boot_scope();
    stable_mapping();
    reconstruction_policy();
    corrections_and_sync();
    utc_and_dst_boundaries();
    puts("PASS time: RTC BCD/OS/STOP/calendar, 27,759 dates, boot isolation, bounded reconstruction, clock corrections, UTC/DST boundaries");
    return 0;
}
