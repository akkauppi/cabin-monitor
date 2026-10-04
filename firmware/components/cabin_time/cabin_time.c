/* SPDX-License-Identifier: MIT
 * Original time/provenance and PCF85063A codec. Register semantics reviewed
 * against NXP PCF85063A Rev. 7.3, 14 July 2026; no vendor driver copied. */
#include "cabin_time.h"
#include <limits.h>
#include <stddef.h>
#include <string.h>

bool cabin_time_sane_utc(int64_t seconds) {
    return seconds >= CABIN_TIME_MIN_UTC_SECONDS && seconds < CABIN_TIME_MAX_UTC_SECONDS;
}

void cabin_time_init(cabin_clock_t *clock, const char *boot_id) {
    if (!clock)
        return;
    memset(clock, 0, sizeof *clock);
    clock->utc_ms = -1;
    clock->uncertainty_ms = UINT32_MAX;
    if (boot_id) {
        size_t length = 0;
        while (length < sizeof clock->boot_id && boot_id[length])
            ++length;
        if (length == sizeof clock->boot_id - 1)
            memcpy(clock->boot_id, boot_id, length);
    }
}

bool cabin_time_set_anchor(cabin_clock_t *clock, uint64_t mono, int64_t utc,
                           cabin_clock_quality_t quality, uint32_t uncertainty) {
    if (!clock || !clock->boot_id[0] || clock->generation == UINT32_MAX ||
        (quality != CABIN_CLOCK_SYNCHRONIZED && quality != CABIN_CLOCK_RTC) ||
        utc < CABIN_TIME_MIN_UTC_SECONDS * 1000 || utc >= CABIN_TIME_MAX_UTC_SECONDS * 1000 ||
        (clock->generation && mono < clock->monotonic_ms))
        return false;
    /* Small periodic SNTP corrections keep the existing mapping continuous.
     * Once cumulative error exceeds one second, start a new generation and
     * mark a straddling window unknown. This is a policy, not SNTP accuracy. */
    int64_t predicted;
    if (clock->quality == CABIN_CLOCK_SYNCHRONIZED && quality == CABIN_CLOCK_SYNCHRONIZED &&
        cabin_time_project(clock, mono, &predicted) &&
        utc - predicted >= -1000 && utc - predicted <= 1000) {
        if (uncertainty > clock->uncertainty_ms)
            clock->uncertainty_ms = uncertainty;
        return true;
    }
    clock->monotonic_ms = mono;
    clock->utc_ms = utc;
    clock->quality = quality;
    clock->uncertainty_ms = uncertainty;
    ++clock->generation;
    return true;
}

bool cabin_time_project(const cabin_clock_t *clock, uint64_t mono, int64_t *utc) {
    if (!clock || !utc || !clock->generation || !clock->boot_id[0] ||
        (clock->quality != CABIN_CLOCK_SYNCHRONIZED && clock->quality != CABIN_CLOCK_RTC) ||
        clock->utc_ms < CABIN_TIME_MIN_UTC_SECONDS * 1000 ||
        clock->utc_ms >= CABIN_TIME_MAX_UTC_SECONDS * 1000)
        return false;
    if (mono >= clock->monotonic_ms) {
        uint64_t delta = mono - clock->monotonic_ms;
        if (delta >= (uint64_t)(CABIN_TIME_MAX_UTC_SECONDS * 1000 - clock->utc_ms))
            return false;
        *utc = clock->utc_ms + (int64_t)delta;
    } else {
        uint64_t delta = clock->monotonic_ms - mono;
        if (delta > (uint64_t)(clock->utc_ms - CABIN_TIME_MIN_UTC_SECONDS * 1000))
            return false;
        *utc = clock->utc_ms - (int64_t)delta;
    }
    return true;
}

bool cabin_time_window(const cabin_clock_t *start, const cabin_clock_t *end,
                       uint64_t start_ms, uint64_t end_ms, int64_t *wall_start,
                       cabin_clock_quality_t *quality) {
    if (!wall_start || !quality)
        return false;
    *wall_start = -1;
    *quality = CABIN_CLOCK_UNKNOWN;
    if (!start || !end || !start->boot_id[0] ||
        memcmp(start->boot_id, end->boot_id, sizeof start->boot_id) || start_ms >= end_ms)
        return false;
    const cabin_clock_t *anchor;
    cabin_clock_quality_t result;
    if (start->generation && start->generation == end->generation) {
        /* Equal generations from distinct snapshots must identify one anchor. */
        if (start->utc_ms != end->utc_ms || start->monotonic_ms != end->monotonic_ms ||
            start->quality != end->quality || start->monotonic_ms > start_ms)
            return false;
        anchor = start;
        result = start->quality;
    } else if (!start->generation && start->quality == CABIN_CLOCK_UNKNOWN &&
               end->generation == 1 && end->quality == CABIN_CLOCK_SYNCHRONIZED &&
               end->monotonic_ms >= start_ms && end->monotonic_ms <= end_ms &&
               end_ms - start_ms <= CABIN_TIME_RECONSTRUCT_LIMIT_MS &&
               end->uncertainty_ms <= CABIN_TIME_MAX_UNCERTAINTY_MS) {
        anchor = end;
        result = CABIN_CLOCK_RECONSTRUCTED;
    } else {
        return false;
    }
    int64_t begin, finish;
    if (!cabin_time_project(anchor, start_ms, &begin) ||
        !cabin_time_project(anchor, end_ms, &finish) || finish <= begin)
        return false;
    *wall_start = begin / 1000;
    *quality = result;
    return true;
}

const char *cabin_time_quality_name(cabin_clock_quality_t quality) {
    switch (quality) {
    case CABIN_CLOCK_SYNCHRONIZED:
        return "synchronized";
    case CABIN_CLOCK_RTC:
        return "rtc";
    case CABIN_CLOCK_RECONSTRUCTED:
        return "reconstructed";
    default:
        return "unknown";
    }
}

static bool leap(unsigned year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}
static unsigned month_days(unsigned year, unsigned month) {
    static const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[month - 1] + (month == 2 && leap(year));
}
static bool bcd(uint8_t input, uint8_t mask, unsigned min, unsigned max, unsigned *out) {
    if ((input & (uint8_t)~mask) || (input & 15) > 9 || (input >> 4) > 9)
        return false;
    unsigned n = (input >> 4) * 10 + (input & 15);
    if (n < min || n > max)
        return false;
    *out = n;
    return true;
}
static uint8_t to_bcd(unsigned n) { return (uint8_t)(((n / 10) << 4) | (n % 10)); }

bool cabin_rtc_decode(uint8_t control, const uint8_t r[7], int64_t *utc) {
    /* EXT_TEST (7), STOP (5), 12_24 (1), reserved/reset bits (6/4/3). */
    if (!r || !utc || (control & 0xfa) || (r[0] & 0x80))
        return false;
    unsigned second, minute, hour, day, month, year;
    if (!bcd(r[0], 0x7f, 0, 59, &second) || !bcd(r[1], 0x7f, 0, 59, &minute) ||
        !bcd(r[2], 0x3f, 0, 23, &hour) || !bcd(r[3], 0x3f, 1, 31, &day) || r[4] > 6 ||
        !bcd(r[5], 0x1f, 1, 12, &month) || !bcd(r[6], 0xff, 24, 99, &year))
        return false;
    year += 2000;
    if (day > month_days(year, month))
        return false;
    int64_t days = 0;
    for (unsigned y = 1970; y < year; ++y)
        days += leap(y) ? 366 : 365;
    for (unsigned m = 1; m < month; ++m)
        days += month_days(year, m);
    days += day - 1;
    *utc = days * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

bool cabin_rtc_encode(int64_t utc, uint8_t r[7]) {
    if (!r || !cabin_time_sane_utc(utc))
        return false;
    unsigned days = (unsigned)(utc / 86400), remaining = days, year = 1970, month = 1;
    while (remaining >= (leap(year) ? 366u : 365u)) {
        remaining -= leap(year) ? 366u : 365u;
        ++year;
    }
    while (remaining >= month_days(year, month)) {
        remaining -= month_days(year, month);
        ++month;
    }
    r[0] = to_bcd((unsigned)(utc % 60));
    r[1] = to_bcd((unsigned)(utc / 60 % 60));
    r[2] = to_bcd((unsigned)(utc / 3600 % 24));
    r[3] = to_bcd(remaining + 1);
    r[4] = (uint8_t)((days + 4) % 7); /* 1970-01-01 Thursday; Sunday=0. */
    r[5] = to_bcd(month);
    r[6] = to_bcd(year - 2000);
    return true;
}
