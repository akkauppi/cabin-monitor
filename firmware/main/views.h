#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    char name[49];
    double temperature, humidity;
    uint32_t age_seconds;
    bool valid, warning, suspect;
} cabin_view_sensor_t;
/* Pages 0..count-1 focus on a tag, count is overview, count+1 is humidity.
 * The caller renders system status at count+2. */
void cabin_view_values(const cabin_view_sensor_t *sensors,unsigned count,unsigned page);
