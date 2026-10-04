/* Includes actor implementation to exercise its real selection/finish routines.
 * Uncalled FreeRTOS scheduling paths are link-discarded; this is explicitly not
 * a simulated task scheduler or a hardware concurrency test. */
#include "../main/storage.c"
#include <stdio.h>
#include <stdlib.h>
static unsigned watchdog_feeds;
esp_err_t esp_task_wdt_reset(void) { watchdog_feeds++; return ESP_OK; }
typedef struct { uint8_t *bytes; size_t size; } memory_t;
static int read_memory(void *context, uint32_t offset, void *data, size_t size) {
    memory_t *m = context; assert((size_t)offset + size <= m->size); memcpy(data, m->bytes + offset, size); return 0;
}
static int write_memory(void *context, uint32_t offset, const void *data, size_t size) {
    memory_t *m = context; const uint8_t *b = data; assert((size_t)offset + size <= m->size);
    for (size_t i = 0; i < size; ++i) { assert((m->bytes[offset+i] & b[i]) == b[i]); m->bytes[offset+i] &= b[i]; }
    return 0;
}
static int erase_memory(void *context, uint32_t offset, size_t size) {
    memory_t *m = context; assert((size_t)offset + size <= m->size); memset(m->bytes + offset, 255, size); return 0;
}
static cabin_record_t make_record(unsigned n, unsigned sensor) {
    cabin_record_t record = {0};
    snprintf(record.record_id, sizeof record.record_id, "%032x", n);
    strcpy(record.boot_id, "0123456789abcdef0123456789abcdef");
    snprintf(record.sensor_id, sizeof record.sensor_id, "AABBCCDD%04X", sensor);
    record.wall_start = 1790949600 + (n / 5) * 300; record.clock_quality = 1;
    cabin_window_reset(&record.window, (n / 5) * 300000);
    record.window.end_ms = record.window.start_ms + 300000;
    record.window.packet_seen = true; record.window.last_packet_ms = record.window.start_ms + 500;
    record.window.last_measurement_ms = record.window.start_ms + 500; record.window.measurement_count = 1;
    record.window.latest.temperature_c = 20.0; record.window.latest.humidity_pct = 50.0;
    record.window.latest.pressure_pa = 100000; record.window.latest.battery_mv = 3000;
    record.window.latest.tx_power_dbm = 4; record.window.latest.rssi_dbm = -60;
    record.window.temperature = (cabin_stat_t){.count=1,.sum=20,.min=20,.max=20};
    record.window.humidity = (cabin_stat_t){.count=1,.sum=50,.min=50,.max=50};
    strcpy(record.window.latest.sensor_id, record.sensor_id); return record;
}
static void append_record(unsigned n, unsigned sensor) {
    cabin_record_t record = make_record(n, sensor), decoded;
    uint8_t encoded[CABIN_RECORD_BYTES], roundtrip[CABIN_RECORD_BYTES];
    assert(cabin_record_encode(&record, encoded)); assert(cabin_record_decode(encoded, sizeof encoded, &decoded));
    assert(cabin_record_encode(&decoded, roundtrip)); assert(!memcmp(encoded, roundtrip, sizeof encoded));
    assert(cabin_journal_append(&journal, encoded, sizeof encoded, NULL) == CABIN_JOURNAL_OK);
}
int main(void) {
    memory_t memory = {.size = 40 * 4096}; memory.bytes = malloc(memory.size); assert(memory.bytes);
    memset(memory.bytes, 255, memory.size);
    cabin_journal_io_t io = {.context=&memory,.size=(uint32_t)memory.size,.read=read_memory,.write=write_memory,.erase=erase_memory};
    assert(cabin_journal_open(&journal, &io) == CABIN_JOURNAL_OK);
    for (unsigned i=1;i<=200;++i) append_record(i, (i-1)%5);
    command_t command = {.kind=COMMAND_BATCH,.sensor_count=5};
    for(unsigned i=0;i<5;++i) snprintf(command.sensor_ids[i],13,"AABBCCDD%04X",i);
    cabin_storage_batch_t batch; assert(make_batch(&command,&batch) == CABIN_JOURNAL_OK);
    assert(batch.count==10 && batch.depth==200);
    for(unsigned i=0;i<5;++i) assert(batch.sequences[i]==200-i);
    for(unsigned i=5;i<10;++i) assert(batch.sequences[i]==i-4);
    assert(batch.oldest_at==make_record(1,0).wall_start);
    puts("PASS: actual actor selection sends latest five sensor windows first and bounded oldest backlog afterward");
    append_record(201,0);
    cabin_record_t empty=make_record(202,0);
    uint64_t empty_start=empty.window.start_ms;
    cabin_window_reset(&empty.window,empty_start);empty.window.end_ms=empty_start+300000;
    uint8_t empty_bytes[CABIN_RECORD_BYTES];assert(cabin_record_encode(&empty,empty_bytes));
    assert(cabin_journal_append(&journal,empty_bytes,sizeof empty_bytes,NULL)==CABIN_JOURNAL_OK);
    assert(make_batch(&command,&batch)==CABIN_JOURNAL_OK);
    assert(batch.sequences[0]==201);
    for(unsigned i=0;i<5;++i)assert(batch.sequences[i]!=202);
    puts("PASS: empty reconnect window cannot hide preceding fresh measurement behind historical backlog");
    uint8_t malformed[256] = {0}; assert(cabin_journal_append(&journal,malformed,sizeof malformed,NULL)==CABIN_JOURNAL_OK);
    assert(make_batch(&command,&batch)==CABIN_JOURNAL_OK); assert(batch.count==10);
    assert(cabin_journal_stats(&journal).quarantine_depth==1 && cabin_journal_stats(&journal).depth==202);
    command_t finish={.kind=COMMAND_FINISH,.count=batch.count,.acknowledged=0x1ff,.quarantined=0x200};
    memcpy(finish.sequences,batch.sequences,sizeof finish.sequences); finish.reasons[9]=422;
    assert(finish_batch(&finish)==CABIN_JOURNAL_OK); assert(finish_batch(&finish)==CABIN_JOURNAL_OK);
    assert(cabin_journal_open(&journal,&io)==CABIN_JOURNAL_OK);
    assert(cabin_journal_stats(&journal).depth==192 && cabin_journal_stats(&journal).quarantine_depth==2);
    puts("PASS: invalid stored codec payload quarantined without blocking; real actor acknowledgement/rejection handling survives reopen and duplicate finish");
    command.sensor_count=0; assert(make_batch(&command,&batch)==CABIN_JOURNAL_OK);
    assert(batch.count==10 && batch.sequences[0]==6);
    puts("PASS: removed sensor assignments still allow old records to drain");
    cabin_record_t unknown=make_record(201,0), decoded; unknown.wall_start=-1;unknown.clock_quality=0;
    uint8_t bytes[CABIN_RECORD_BYTES]; assert(cabin_record_encode(&unknown,bytes));
    assert(cabin_record_decode(bytes,sizeof bytes,&decoded)); assert(decoded.wall_start==-1 && decoded.clock_quality==0);
    unknown.wall_start=-2; assert(!cabin_record_encode(&unknown,bytes)); unknown.wall_start=-1;
    assert(cabin_record_encode(&unknown,bytes)); bytes[84]=254;
    assert(!cabin_record_decode(bytes,sizeof bytes,&decoded));
    assert(cabin_record_encode(&unknown,bytes)); memset(bytes+84,0,8); bytes[91]=128;
    assert(!cabin_record_decode(bytes,sizeof bytes,&decoded));
    assert(cabin_record_encode(&unknown,bytes));
    unknown.window.latest.rssi_dbm=-128; assert(cabin_record_encode(&unknown,bytes));
    assert(cabin_record_decode(bytes,sizeof bytes,&decoded) && decoded.window.latest.rssi_dbm==-128);
    unknown.window.latest.rssi_dbm=127; assert(cabin_record_encode(&unknown,bytes));
    assert(cabin_record_decode(bytes,sizeof bytes,&decoded) && decoded.window.latest.rssi_dbm==127);
    bytes[255]=1; assert(!cabin_record_decode(bytes,sizeof bytes,&decoded));
    assert(!cabin_record_decode(bytes,sizeof bytes-1,&decoded));
    cabin_storage_note_loss(3); cabin_storage_note_loss(4); assert(atomic_load(&lost_before_append)==7);
    remove_reported_loss(3); assert(atomic_load(&lost_before_append)==4);
    assert(watchdog_feeds>0); free(memory.bytes);
    puts("PASS: loss aggregation and codec immutable byte roundtrip/time-unknown/rejected reserved bytes");
    puts("storage selection tests passed; task scheduling and timing remain target tests"); return 0;
}
