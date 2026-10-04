#include "wire.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void) {
    cabin_config_t config = {0};
    strcpy(config.gateway_id, "gateway-demo");
    cabin_record_t records[6] = {0};
    cabin_sensor_t sensor = {0};
    for (unsigned i = 0; i < 6; i++) {
        snprintf(records[i].record_id, 33, "%032u", i + 1);
        strcpy(records[i].boot_id, "0123456789abcdef0123456789abcdef");
        strcpy(records[i].sensor_id, "CBB8334C884F");
        unsigned interval = i < 3 ? 60000 : 300000;
        cabin_window_reset(&records[i].window, (i % 3) * interval);
        records[i].window.end_ms = ((i % 3) + 1) * interval;
        records[i].clock_quality = 1;
        records[i].wall_start = 1790935200 + (i % 3) * (interval / 1000);
    }
    uint8_t raw[] = {5,  0x12, 0xfc, 0x53, 0x94, 0xc3, 0x7c, 0,    4,    0xff, 0xfc, 4,
                     12, 0xac, 0x36, 0x42, 0,    0xcd, 0xcb, 0xb8, 0x33, 0x4c, 0x88, 0x4f};
    cabin_reading_t reading;
    assert(cabin_decode_rawv2(raw, sizeof raw, -65, &reading));
    assert(cabin_observe(&sensor, &records[0].window, &reading, 1000));
    /* Unknown-time measurement must remain null, not be relabeled as upload time. */
    records[2].wall_start = -1;
    records[2].clock_quality = 0;
    reading.sequence++;
    assert(cabin_observe(&sensor, &records[2].window, &reading, 121000));
    memset(&sensor, 0, sizeof sensor);
    assert(cabin_observe(&sensor, &records[3].window, &reading, 1000));
    records[5].wall_start = -1;
    records[5].clock_quality = 0;
    records[1].clock_quality = 3;
    records[3].clock_quality = 2;
    reading.sequence++;
    assert(cabin_observe(&sensor, &records[5].window, &reading, 601000));
    for (unsigned i = 0; i < 6; i++) {
        uint8_t payload[CABIN_RECORD_BYTES];
        cabin_record_t restored;
        assert(cabin_record_encode(&records[i], payload));
        assert(cabin_record_decode(payload, sizeof payload, &restored));
        cJSON *before = cabin_wire_record(&records[i]);
        cJSON *after = cabin_wire_record(&restored);
        assert(cJSON_Compare(before, after, true));
        cJSON_Delete(before);
        cJSON_Delete(after);
        records[i] = restored;
    }
    char *json = cabin_wire_envelope(&config, records[0].boot_id, 900000, 6, records[0].wall_start, records, 6);
    assert(json);
    puts(json);
    free(json);
}
