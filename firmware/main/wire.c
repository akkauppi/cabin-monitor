#include "wire.h"
#include "version.h"
#include <math.h>
static void number(cJSON *j, const char *key, double value) {
    if (isfinite(value))
        cJSON_AddNumberToObject(j, key, value);
    else
        cJSON_AddNullToObject(j, key);
}
static cJSON *stats(const cabin_stat_t *s) {
    cJSON *j = cJSON_CreateObject();
    if (!j)
        return NULL;
    cJSON_AddNumberToObject(j, "count", s->count);
    cJSON_AddNumberToObject(j, "sum", s->sum);
    number(j, "min", s->min);
    number(j, "max", s->max);
    return j;
}
static void stamp(cJSON *j, const char *key, const cabin_record_t *r, uint64_t mono, bool present) {
    if (r->wall_start < 0 || !present)
        cJSON_AddNullToObject(j, key);
    else
        cJSON_AddNumberToObject(
            j, key, (double)(r->wall_start + (int64_t)((mono - r->window.start_ms) / 1000)));
}
cJSON *cabin_wire_record(const cabin_record_t *r) {
    cJSON *j = cJSON_CreateObject(), *latest = cJSON_CreateObject();
    if (!j || !latest) {
        cJSON_Delete(j);
        cJSON_Delete(latest);
        return NULL;
    }
    const cabin_window_t *w = &r->window;
    bool present = w->measurement_count > 0;
    cJSON_AddStringToObject(j, "record_id", r->record_id);
    cJSON_AddStringToObject(j, "sensor_id", r->sensor_id);
    cJSON_AddStringToObject(j, "boot_id", r->boot_id);
    static const char *qualities[] = {"unknown", "synchronized", "rtc", "reconstructed"};
    cJSON_AddStringToObject(j, "clock_quality", r->wall_start < 0 ? "unknown" : qualities[r->clock_quality <= 3 ? r->clock_quality : 0]);
    stamp(j, "window_start", r, w->start_ms, true);
    stamp(j, "window_end", r, w->end_ms, true);
    stamp(j, "last_measurement_at", r, w->last_measurement_ms, present);
    stamp(j, "last_packet_at", r, w->last_packet_ms, w->packet_seen);
    cJSON_AddNumberToObject(j, "monotonic_start_ms", (double)w->start_ms);
    cJSON_AddNumberToObject(j, "monotonic_end_ms", (double)w->end_ms);
    cJSON_AddNumberToObject(j, "measurement_count", w->measurement_count);
    number(latest, "temperature_c", present ? w->latest.temperature_c : NAN);
    number(latest, "humidity_pct", present ? w->latest.humidity_pct : NAN);
    number(latest, "pressure_pa", present ? w->latest.pressure_pa : NAN);
    number(latest, "battery_mv", present ? w->latest.battery_mv : NAN);
    number(latest, "tx_power_dbm", present ? w->latest.tx_power_dbm : NAN);
    number(latest, "rssi_dbm", present ? w->latest.rssi_dbm : NAN);
    number(latest, "sequence", present && w->latest.sequence != 65535 ? w->latest.sequence : NAN);
    cJSON_AddItemToObject(j, "latest", latest);
    cJSON_AddItemToObject(j, "temperature", stats(&w->temperature));
    cJSON_AddItemToObject(j, "humidity", stats(&w->humidity));
    cJSON_AddNumberToObject(j, "quality_flags", w->quality_flags);
    return j;
}
char *cabin_wire_envelope(const cabin_config_t *c, const char *boot, uint64_t uptime,
                          unsigned depth, int64_t oldest_queued_at, const cabin_record_t *records, unsigned count) {
    cJSON *j = cJSON_CreateObject(), *a = cJSON_CreateArray();
    if (!j || !a) {
        cJSON_Delete(j);
        cJSON_Delete(a);
        return NULL;
    }
    cJSON_AddNumberToObject(j, "schema_version", 1);
    cJSON_AddStringToObject(j, "gateway_id", c->gateway_id);
    cJSON_AddStringToObject(j, "firmware_version", CABIN_FIRMWARE_VERSION);
    cJSON_AddStringToObject(j, "boot_id", boot);
    cJSON_AddNumberToObject(j, "uptime_ms", (double)uptime);
    cJSON_AddNumberToObject(j, "queue_depth", depth);
    if (oldest_queued_at >= 0)
        cJSON_AddNumberToObject(j, "oldest_queued_at", (double)oldest_queued_at);
    else
        cJSON_AddNullToObject(j, "oldest_queued_at");
    cJSON_AddItemToObject(j, "records", a);
    for (unsigned i = 0; i < count; i++) {
        cJSON *r = cabin_wire_record(&records[i]);
        if (!r) {
            cJSON_Delete(j);
            return NULL;
        }
        cJSON_AddItemToArray(a, r);
    }
    char *result = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return result;
}
