#include "cabin_core.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static void unhex(const char *s, uint8_t *p) {
    for (size_t i = 0; i < strlen(s) / 2; i++) {
        unsigned v;
        assert(sscanf(s + 2 * i, "%2x", &v) == 1);
        p[i] = (uint8_t)v;
    }
}
static void near(double a, double b) { assert(fabs(a - b) < 0.00001); }
int main(void) {
    uint8_t p[24], ad[40];
    cabin_reading_t r;
    unhex("0512FC5394C37C0004FFFC040CAC364200CDCBB8334C884F", p);
    assert(cabin_decode_rawv2(p, 24, -65, &r));
    near(r.temperature_c, 24.3);
    near(r.humidity_pct, 53.49);
    near(r.pressure_pa, 100044);
    near(r.battery_mv, 2977);
    near(r.tx_power_dbm, 4);
    assert(r.sequence == 205);
    assert(strcmp(r.sensor_id, "CBB8334C884F") == 0);
    ad[0] = 2;
    ad[1] = 1;
    ad[2] = 6;
    ad[3] = 27;
    ad[4] = 255;
    ad[5] = 0x99;
    ad[6] = 4;
    memcpy(ad + 7, p, 24);
    assert(cabin_decode_ad(ad, 31, -65, &r));
    for (size_t n = 0; n < 31; n++)
        assert(!cabin_decode_ad(ad, n, -65, &r));
    ad[0] = 255;
    assert(!cabin_decode_ad(ad, 31, -65, &r));
    assert(!cabin_decode_rawv2(p, 23, 0, &r));
    p[0] = 6;
    assert(!cabin_decode_rawv2(p, 24, 0, &r));
    unhex("058001000000008001800180010000000000CBB8334C884F", p);
    assert(cabin_decode_rawv2(p, 24, 0, &r));
    near(r.temperature_c, -163.835);
    assert(r.quality_flags & CABIN_SUSPECT);
    p[1] = 0xfe;
    p[2] = 0x3d;
    assert(cabin_decode_rawv2(p, 24, 0, &r));
    near(r.temperature_c, -2.255);
    unhex("057FFFFFFEFFFE7FFF7FFF7FFFFFDEFEFFFECBB8334C884F", p);
    assert(cabin_decode_rawv2(p, 24, 0, &r));
    near(r.humidity_pct, 163.835);
    assert(r.quality_flags & CABIN_SUSPECT);
    unhex("058000FFFFFFFF800080008000FFFFFFFFFFFFFFFFFFFFFF", p);
    assert(cabin_decode_rawv2(p, 24, 0, &r));
    assert(isnan(r.temperature_c) && isnan(r.humidity_pct) && isnan(r.pressure_pa) &&
           isnan(r.battery_mv) && isnan(r.tx_power_dbm));
    assert(r.quality_flags & CABIN_MISSING_ID);
    unhex("0512FC5394C37C0004FFFC040CAC364200CDCBB8334C884F", p);
    assert(cabin_decode_rawv2(p, 24, -65, &r));
    cabin_sensor_t s = {0};
    cabin_window_t w;
    cabin_window_reset(&w, 0);
    assert(cabin_observe(&s, &w, &r, 100));
    assert(!cabin_observe(&s, &w, &r, 200));
    assert(w.measurement_count == 1 && s.last_valid_ms == 100 && s.last_packet_ms == 200);
    r.sequence = 65534;
    assert(cabin_observe(&s, &w, &r, 300));
    r.sequence = 0;
    assert(cabin_observe(&s, &w, &r, 400));
    r.sequence = 65534;
    assert(!cabin_observe(&s, &w, &r, 500));
    r.sequence = 10;
    assert(cabin_observe(&s, &w, &r, 600));
    r.sequence = 0;
    assert(cabin_observe(&s, &w, &r, 40000)); /* restart */
    assert(w.measurement_count == 5);
    near(w.temperature.sum, 121.5);
    cabin_window_reset(&w, 60000);
    assert(!cabin_observe(&s, &w, &r, 61000));
    assert(w.measurement_count == 0 && isnan(w.latest.temperature_c));
    assert(s.last_valid_ms == 40000);
    r.sequence = 65535;
    r.quality_flags |= CABIN_MISSING_SEQUENCE;
    assert(!cabin_observe(&s, &w, &r, 62000));
    assert(w.quality_flags & CABIN_SEQUENCE_AMBIGUOUS);
    /* Every malformed AD length is bounded, also under sanitizers. */
    for (unsigned n = 0; n < 256; n++) {
        memset(ad, n, sizeof ad);
        cabin_decode_ad(ad, sizeof ad, 0, &r);
    }
    puts("PASS RAWv2 official valid/min/max/unavailable vectors; negative; safe AD/truncation; "
         "repeat/wrap/restart; empty windows; progression/freshness");
}
