#pragma once
#include <stdbool.h>
#include <stdint.h>

/* These values are part of the journal codec; append, never renumber. */
typedef enum {
    CABIN_CLOCK_UNKNOWN = 0,
    CABIN_CLOCK_SYNCHRONIZED = 1,
    CABIN_CLOCK_RTC = 2,
    CABIN_CLOCK_RECONSTRUCTED = 3
} cabin_clock_quality_t;
#define CABIN_TIME_MIN_UTC_SECONDS INT64_C(1704067200) /* 2024-01-01 UTC */
#define CABIN_TIME_MAX_UTC_SECONDS INT64_C(4102444800) /* 2100-01-01, exclusive */
/* Conservative reconstruction policy, not a measured clock-accuracy claim. */
#define CABIN_TIME_RECONSTRUCT_LIMIT_MS UINT64_C(600000)
#define CABIN_TIME_MAX_UNCERTAINTY_MS UINT32_C(5000)

typedef struct {
    char boot_id[33];
    uint64_t monotonic_ms;
    int64_t utc_ms;
    uint32_t generation, uncertainty_ms;
    cabin_clock_quality_t quality;
} cabin_clock_t;

/* Caller owns synchronization; take a struct-copy snapshot under the same lock
 * used to set anchors. All intervals and ages remain monotonic. */
void cabin_time_init(cabin_clock_t *clock, const char *boot_id);
bool cabin_time_set_anchor(cabin_clock_t *clock, uint64_t monotonic_ms, int64_t utc_ms,
                           cabin_clock_quality_t quality, uint32_t uncertainty_ms);
bool cabin_time_project(const cabin_clock_t *clock, uint64_t monotonic_ms, int64_t *utc_ms);
/* Returns false, wall_start=-1 and UNKNOWN when provenance is insufficient.
 * Resolve before immutable record creation. Never use this to rewrite a record.
 * Unknown -> first synchronized anchor can reconstruct at most ten minutes in
 * this boot with an explicitly accepted anchor uncertainty <= five seconds.
 * A window crossing a correction >1 second or quality change is unknown.
 * Routine SNTP updates <=1 second keep the original anchor and generation. */
bool cabin_time_window(const cabin_clock_t *at_start, const cabin_clock_t *at_end,
                       uint64_t start_ms, uint64_t end_ms, int64_t *wall_start_seconds,
                       cabin_clock_quality_t *quality);
const char *cabin_time_quality_name(cabin_clock_quality_t quality);
bool cabin_time_sane_utc(int64_t utc_seconds);

/* Pure PCF85063A calendar codec. regs[] is registers 0x04..0x0a, in one burst.
 * 24-hour UTC only, years 2024..2099. STOP, test mode, OS, invalid BCD/calendar,
 * and nonzero reserved time-register bits are rejected. */
bool cabin_rtc_decode(uint8_t control1, const uint8_t regs[7], int64_t *utc_seconds);
bool cabin_rtc_encode(int64_t utc_seconds, uint8_t regs[7]);
