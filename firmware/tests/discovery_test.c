#include "cabin_discovery.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    cabin_discovery_t state = {0};
    cabin_reading_t r = {.sensor_id="CBB8334C884F",.temperature_c=24.3,.humidity_pct=53.49,.rssi_dbm=-75,.sequence=65534};
    assert(!cabin_discovery_observe(&state,&r,100));
    assert(!cabin_discovery_start(&state,100,0));
    assert(!cabin_discovery_start(&state,100,301));
    assert(cabin_discovery_start(&state,100,45));
    assert(!cabin_discovery_observe(&state,&r,99));
    assert(cabin_discovery_observe(&state,&r,100));
    r.rssi_dbm=-90;
    assert(cabin_discovery_observe(&state,&r,300));
    const cabin_candidate_t *c=cabin_discovery_find(&state,r.sensor_id);
    assert(c && c->packet_count==2 && c->window.measurement_count==1);
    assert(c->sensor.last_packet_ms==300 && c->sensor.last_valid_ms==100);
    assert(c->rssi_min==-90 && c->rssi_max==-75);
    r.sequence=0;
    assert(cabin_discovery_observe(&state,&r,400));
    assert(c->window.measurement_count==2);
    r.sequence=42; r.temperature_c=NAN; r.humidity_pct=NAN;
    assert(cabin_discovery_observe(&state,&r,500));
    assert(c->window.measurement_count==2 && c->sensor.last_valid_ms==400);
    for (unsigned i=0;i<16;i++) {
        snprintf(r.sensor_id,sizeof r.sensor_id,"CBB8334C%04X",i);
        cabin_discovery_observe(&state,&r,600);
    }
    assert(state.count==16 && state.overflow==1);
    assert(!cabin_discovery_observe(&state,&r,45100));
    cabin_discovery_stop(&state);
    assert(!cabin_discovery_observe(&state,&r,1000));
    assert(state.count==16); /* A completed report stays inspectable in RAM. */
    assert(cabin_discovery_start(&state,1000,60) && state.count==0);
    puts("PASS temporary discovery: explicit start/expiry, bounded neighbors, sequence wrap/duplicates, packet vs measurement ages, RSSI range and reset");
}
