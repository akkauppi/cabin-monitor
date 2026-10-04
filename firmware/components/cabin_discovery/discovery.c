#include "cabin_discovery.h"
#include <limits.h>
#include <string.h>
bool cabin_discovery_start(cabin_discovery_t *s, uint64_t now, unsigned seconds) {
    if (!s || !seconds || seconds > CABIN_DISCOVERY_SECONDS_MAX ||
        now > UINT64_MAX - (uint64_t)seconds * 1000) return false;
    memset(s, 0, sizeof *s);
    s->started_ms = now;
    s->until_ms = now + (uint64_t)seconds * 1000;
    return true;
}
void cabin_discovery_stop(cabin_discovery_t *s) { if (s) s->until_ms = 0; }
const cabin_candidate_t *cabin_discovery_find(const cabin_discovery_t *s, const char *id) {
    if (!s || !id) return NULL;
    for (unsigned i = 0; i < s->count; i++)
        if (!strcmp(s->candidates[i].sensor_id, id)) return &s->candidates[i];
    return NULL;
}
bool cabin_discovery_observe(cabin_discovery_t *s, const cabin_reading_t *r, uint64_t at) {
    if (!s || !r || !s->until_ms || at < s->started_ms || at >= s->until_ms ||
        strlen(r->sensor_id) != 12) return false;
    unsigned index = 0;
    while (index < s->count && strcmp(s->candidates[index].sensor_id, r->sensor_id)) index++;
    if (index == s->count) {
        if (s->count == CABIN_DISCOVERY_LIMIT) {
            if (s->overflow < UINT32_MAX) s->overflow++;
            return false;
        }
        s->count++;
        cabin_candidate_t *c = &s->candidates[index];
        strcpy(c->sensor_id, r->sensor_id);
        cabin_window_reset(&c->window, s->started_ms);
        c->rssi_min = c->rssi_max = r->rssi_dbm;
    }
    cabin_candidate_t *c = &s->candidates[index];
    if (c->packet_count && at < c->sensor.last_packet_ms) return false;
    c->packet = *r;
    if (c->packet_count < UINT32_MAX) c->packet_count++;
    if (r->rssi_dbm < c->rssi_min) c->rssi_min = r->rssi_dbm;
    if (r->rssi_dbm > c->rssi_max) c->rssi_max = r->rssi_dbm;
    cabin_observe(&c->sensor, &c->window, r, at);
    return true;
}
