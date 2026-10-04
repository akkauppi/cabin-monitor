#include "cabin_record.h"
#include <float.h>
#include <math.h>
#include <string.h>
_Static_assert(sizeof(double) == 8, "Journal codec requires IEEE binary64");
_Static_assert(DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024, "Journal codec requires IEEE binary64");
static void put(uint8_t **p, uint64_t n, unsigned bytes) {
    for (unsigned i=0;i<bytes;i++) { *(*p)++ = (uint8_t)n; n >>= 8; }
}
static uint64_t get(const uint8_t **p,unsigned bytes) {
    uint64_t n=0; for(unsigned i=0;i<bytes;i++) n|=(uint64_t)*(*p)++<<(i*8); return n;
}
static void put_double(uint8_t **p,double n) { uint64_t bits; memcpy(&bits,&n,8); put(p,bits,8); }
static double get_double(const uint8_t **p) { uint64_t bits=get(p,8); double n; memcpy(&n,&bits,8); return n; }
static bool hex(const char *s,unsigned length,bool upper) {
    for(unsigned i=0;i<length;i++) if(!((s[i]>='0'&&s[i]<='9')||(upper?(s[i]>='A'&&s[i]<='F'):(s[i]>='a'&&s[i]<='f'))))return false;
    return s[length]==0;
}
static bool valid(const cabin_record_t *r) {
    if(!hex(r->record_id,32,false)||!hex(r->boot_id,32,false)||!hex(r->sensor_id,12,true)||r->clock_quality>3)return false;
    const cabin_window_t *w=&r->window;
    if(w->end_ms<w->start_ms||w->end_ms-w->start_ms>300000||w->measurement_count>100000)return false;
    if(r->wall_start < -1 || (r->wall_start<0)!=(r->clock_quality==0))return false;
    if(r->wall_start>=0&&(r->wall_start<1704067200||r->wall_start>=4102444800LL))return false;
    if(w->measurement_count&&(w->last_measurement_ms<w->start_ms||w->last_measurement_ms>w->end_ms))return false;
    if(w->packet_seen&&(w->last_packet_ms<w->start_ms||w->last_packet_ms>w->end_ms))return false;
    if(w->temperature.count>w->measurement_count||w->humidity.count>w->measurement_count)return false;
    return true;
}
static void put_stat(uint8_t **p,const cabin_stat_t *s) { put(p,s->count,4);put_double(p,s->sum);put_double(p,s->min);put_double(p,s->max); }
static void get_stat(const uint8_t **p,cabin_stat_t *s) { s->count=(uint32_t)get(p,4);s->sum=get_double(p);s->min=get_double(p);s->max=get_double(p); }
bool cabin_record_encode(const cabin_record_t *r,uint8_t out[CABIN_RECORD_BYTES]) {
    if(!r||!out||!valid(r))return false;
    memset(out,0,CABIN_RECORD_BYTES); memcpy(out,"CR02",4);
    out[4]=1;out[5]=r->clock_quality;out[6]=r->window.packet_seen;
    uint8_t *p=out+8;
    memcpy(p,r->record_id,32);p+=32;memcpy(p,r->boot_id,32);p+=32;memcpy(p,r->sensor_id,12);p+=12;
    put(&p,(uint64_t)r->wall_start,8);
    const cabin_window_t *w=&r->window;
    put(&p,w->start_ms,8);put(&p,w->end_ms,8);put(&p,w->last_measurement_ms,8);put(&p,w->last_packet_ms,8);
    put(&p,w->measurement_count,4);put_stat(&p,&w->temperature);put_stat(&p,&w->humidity);
    put_double(&p,w->latest.temperature_c);put_double(&p,w->latest.humidity_pct);put_double(&p,w->latest.pressure_pa);
    put_double(&p,w->latest.battery_mv);put_double(&p,w->latest.tx_power_dbm);
    put(&p,(uint8_t)w->latest.rssi_dbm,1);put(&p,w->latest.sequence,2);put(&p,w->latest.quality_flags,2);put(&p,w->quality_flags,2);
    return (size_t)(p-out)<=CABIN_RECORD_BYTES;
}
bool cabin_record_decode(const uint8_t *in,size_t n,cabin_record_t *r) {
    if(!in||!r||n!=CABIN_RECORD_BYTES||memcmp(in,"CR02",4)||in[4]!=1||in[6]>1||in[7])return false;
    for(unsigned i=231;i<CABIN_RECORD_BYTES;i++)if(in[i])return false;
    memset(r,0,sizeof *r);r->clock_quality=in[5];r->window.packet_seen=in[6];
    const uint8_t *p=in+8;
    memcpy(r->record_id,p,32);p+=32;memcpy(r->boot_id,p,32);p+=32;memcpy(r->sensor_id,p,12);p+=12;
    uint64_t wall=get(&p,8);
    /* Reject noncanonical negative encodings and oversized unsigned values
     * before casting; unsigned-to-signed overflow is implementation-defined. */
    if(wall!=UINT64_MAX&&(wall<UINT64_C(1704067200)||wall>=UINT64_C(4102444800)))return false;
    r->wall_start=wall==UINT64_MAX?-1:(int64_t)wall;
    cabin_window_t *w=&r->window;
    w->start_ms=get(&p,8);w->end_ms=get(&p,8);w->last_measurement_ms=get(&p,8);w->last_packet_ms=get(&p,8);
    w->measurement_count=(uint32_t)get(&p,4);get_stat(&p,&w->temperature);get_stat(&p,&w->humidity);
    w->latest.temperature_c=get_double(&p);w->latest.humidity_pct=get_double(&p);w->latest.pressure_pa=get_double(&p);
    w->latest.battery_mv=get_double(&p);w->latest.tx_power_dbm=get_double(&p);
    unsigned rssi=(unsigned)get(&p,1);
    w->latest.rssi_dbm=(int8_t)(rssi<=127?(int)rssi:(int)rssi-256);
    w->latest.sequence=(uint16_t)get(&p,2);w->latest.quality_flags=(uint16_t)get(&p,2);w->quality_flags=(uint16_t)get(&p,2);
    memcpy(w->latest.sensor_id,r->sensor_id,13);
    return valid(r);
}
