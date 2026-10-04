#include "ack.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define ID1 "00000000000000000000000000000001"
#define ID2 "00000000000000000000000000000002"
#define ID3 "00000000000000000000000000000003"
#define JSON(acks, rejects) "{\"schema_version\":1,\"server_time\":1790935200,\"acknowledged\":" acks ",\"rejected\":" rejects "}"
#define REJECT(id, code, retry) "{\"record_id\":\"" id "\",\"code\":\"" code "\",\"retryable\":" retry "}"
static cabin_record_t records[3];
static cabin_ack_t parse(const char *json, unsigned count) {
    cabin_ack_t result;
    assert(cabin_ack_parse(json, records, count, &result));
    assert(!(result.acknowledged & result.quarantined));
    return result;
}
static void invalid(const char *json) {
    cabin_ack_t result;
    memset(&result, 0xff, sizeof result);
    assert(!cabin_ack_parse(json, records, 3, &result));
    assert(!result.acknowledged && !result.quarantined && !result.retry && !result.quota);
}
int main(void) {
    strcpy(records[0].record_id, ID1); strcpy(records[1].record_id, ID2); strcpy(records[2].record_id, ID3);
    cabin_ack_t r = parse(JSON("[\"" ID1 "\",\"" ID2 "\",\"" ID3 "\"]", "[]"), 3);
    assert(r.acknowledged == 7 && !r.retry && !r.quarantined);
    r = parse(JSON("[]", "[]"), 0); assert(!r.retry);
    r = parse(JSON("[\"" ID1 "\"]", "[]"), 3);
    assert(r.acknowledged == 1 && r.retry && !r.quarantined);
    r = parse(JSON("[\"" ID1 "\"]", "[" REJECT(ID2, "invalid_record", "false") "," REJECT(ID3, "quota_exhausted", "true") "]"), 3);
    assert(r.acknowledged == 1 && r.quarantined == 2 && r.reasons[1] == 1 && r.retry && r.quota);
    r = parse(JSON("[\"" ID1 "\"]", "[" REJECT(ID1, "storage_unavailable", "true") "]"), 1);
    assert(!r.acknowledged && !r.quarantined && r.retry);
    r = parse(JSON("[\"" ID1 "\"]", "[" REJECT(ID1, "expired_record", "false") "]"), 1);
    assert(!r.acknowledged && !r.quarantined && r.retry);
    r = parse(JSON("[]", "[" REJECT(ID1, "future_unknown_error", "false") "]"), 1);
    assert(!r.acknowledged && !r.quarantined && r.retry);
    r = parse(JSON("[]", "[" REJECT(ID1, "expired_record", "false") "," REJECT(ID1, "storage_unavailable", "true") "]"), 1);
    assert(!r.quarantined && r.retry);
    r = parse(JSON("[]", "[" REJECT(ID1, "invalid_record", "false") "," REJECT(ID1, "future_record", "false") "]"), 1);
    assert(!r.quarantined && r.retry);
    r = parse(JSON("[]", "[" REJECT(ID1, "sensor_not_registered", "false") "," REJECT(ID2, "record_conflict", "false") "," REJECT(ID3, "future_record", "false") "]"), 3);
    assert(r.quarantined == 7 && !r.retry && r.reasons[0] == 2 && r.reasons[1] == 3 && r.reasons[2] == 5);
    r = parse(JSON("[]", "[" REJECT(ID1, "expired_record", "false") "]"), 1);
    assert(r.quarantined == 1 && r.reasons[0] == 4);
    /* Local interrupted append retries may produce two journal handles with the
     * same immutable observation ID: a durable server ack covers both. */
    strcpy(records[1].record_id, ID1);
    r = parse(JSON("[\"" ID1 "\",\"" ID1 "\"]", "[]"), 2);
    assert(r.acknowledged == 3 && !r.retry);
    strcpy(records[1].record_id, ID2);
    invalid(NULL); invalid("{"); invalid("[]"); invalid("{} ");
    invalid("{\"schema_version\":1,\"acknowledged\":[],\"rejected\":[]}");
    invalid("{\"schema_version\":1,\"schema_version\":1,\"server_time\":1,\"acknowledged\":[],\"rejected\":[]}");
    invalid(JSON("[null]", "[]")); invalid(JSON("[\"bad-id\"]", "[]"));
    invalid(JSON("[]", "[" REJECT(ID1, "invalid_record", "\"false\"") "]"));
    invalid(JSON("[]", "[{}]")); invalid(JSON("[]", "[]") "trailing");
    invalid("[[[[[[[[[0]]]]]]]]]");
    char huge[8194]; memset(huge, ' ', sizeof huge); huge[sizeof huge - 1] = 0; invalid(huge);
    char excessive[1400] = "{\"schema_version\":1,\"server_time\":1,\"acknowledged\":[";
    for (unsigned i = 0; i < 21; ++i) strcat(excessive, i ? ",\"" ID1 "\"" : "\"" ID1 "\"");
    strcat(excessive, "],\"rejected\":[]}"); invalid(excessive);
    assert(!cabin_ack_parse(JSON("[]", "[]"), records, 11, &r));
    assert(!cabin_ack_parse(JSON("[]", "[]"), NULL, 1, &r));
    assert(!cabin_ack_parse(JSON("[]", "[]"), records, 1, NULL));
    puts("PASS actual ACK parser: explicit masks, lost/missing outcomes, duplicate IDs, malformed and bounded JSON, contradictory replies, partial acceptance and quota retry");
}
