#include "cabin_journal.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SMALL_SIZE (6u * CABIN_JOURNAL_SECTOR_SIZE)
typedef struct { uint8_t *data; uint32_t size; int64_t budget; uint64_t changed, erases; } nor_t;
static int nor_read(void *context, uint32_t offset, void *data, size_t size) {
    nor_t *nor = context; assert(offset <= nor->size && size <= nor->size - offset);
    memcpy(data, nor->data + offset, size); return 0;
}
static int nor_write(void *context, uint32_t offset, const void *data, size_t size) {
    nor_t *nor = context; const uint8_t *bytes = data;
    assert(offset <= nor->size && size <= nor->size - offset);
    for (size_t i = 0; i < size; ++i) {
        if (nor->budget == 0) return -1;
        assert((nor->data[offset + i] & bytes[i]) == bytes[i]);
        nor->data[offset + i] &= bytes[i]; nor->changed++;
        if (nor->budget > 0) nor->budget--;
    }
    return 0;
}
static int nor_erase(void *context, uint32_t offset, size_t size) {
    nor_t *nor = context; assert(offset % CABIN_JOURNAL_SECTOR_SIZE == 0);
    assert(size == CABIN_JOURNAL_SECTOR_SIZE); nor->erases++;
    for (size_t i = 0; i < size; ++i) {
        if (nor->budget == 0) return -1;
        nor->data[offset + i] = 255; nor->changed++;
        if (nor->budget > 0) nor->budget--;
    }
    return 0;
}
static nor_t memory(uint32_t size) {
    nor_t nor = {.data = malloc(size), .size = size, .budget = -1};
    assert(nor.data); memset(nor.data, 255, size); return nor;
}
static cabin_journal_result_t mount(cabin_journal_t *j, nor_t *nor) {
    cabin_journal_io_t io = {.context = nor, .size = nor->size, .read = nor_read, .write = nor_write, .erase = nor_erase};
    return cabin_journal_open(j, &io);
}
static cabin_journal_record_t append(cabin_journal_t *j, unsigned value) {
    cabin_journal_record_t record; uint8_t payload[256]; memset(payload, (int)(value & 255), sizeof(payload));
    memcpy(payload, &value, sizeof(value));
    assert(cabin_journal_append(j, payload, sizeof(payload), &record) == CABIN_JOURNAL_OK); return record;
}
static unsigned value(const cabin_journal_record_t *record) {
    unsigned result; memcpy(&result, record->payload, sizeof(result)); return result;
}
static unsigned count(cabin_journal_t *j, bool reverse) {
    uint64_t cursor = reverse ? UINT64_MAX : 0, previous = cursor;
    cabin_journal_record_t record; unsigned n = 0; cabin_journal_result_t result;
    while ((result = cabin_journal_next(j, &cursor, reverse, &record)) == CABIN_JOURNAL_OK) {
        assert(reverse ? cursor < previous : cursor > previous); previous = cursor; n++;
    }
    assert(result == CABIN_JOURNAL_END); assert(n == cabin_journal_stats(j).depth); return n;
}
static void basic(void) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    assert(cabin_journal_stats(&j).capacity == 18);
    cabin_journal_record_t first = append(&j, 1), second = append(&j, 2), fetched;
    assert(first.sequence == 1 && second.sequence == 2);
    assert(cabin_journal_read(&j, first.sequence, &fetched) == CABIN_JOURNAL_OK);
    assert(!memcmp(first.payload, fetched.payload, first.size));
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(count(&j, false) == 2);
    assert(cabin_journal_ack(&j, &first) == CABIN_JOURNAL_OK);
    assert(cabin_journal_ack(&j, &first) == CABIN_JOURNAL_OK);
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(count(&j, true) == 1);
    uint64_t cursor = 0; assert(cabin_journal_next(&j, &cursor, false, &fetched) == CABIN_JOURNAL_OK);
    assert(value(&fetched) == 2); assert(cabin_journal_stats(&j).loss_count == 0);
    free(nor.data); puts("PASS: durable append, immutable retry, idempotent persisted acknowledgement, bidirectional iteration");
}
static void append_and_ack_cuts(void) {
    nor_t base = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &base) == CABIN_JOURNAL_OK);
    cabin_journal_record_t first = append(&j, 10);
    uint8_t *snapshot = malloc(base.size); assert(snapshot); memcpy(snapshot, base.data, base.size);
    for (int cut = 0; cut <= 420; ++cut) {
        memcpy(base.data, snapshot, base.size); base.budget = -1; assert(mount(&j, &base) == CABIN_JOURNAL_OK);
        base.budget = cut; unsigned payload = 11; cabin_journal_record_t created;
        cabin_journal_result_t result = cabin_journal_append(&j, &payload, sizeof(payload), &created);
        if (result != CABIN_JOURNAL_OK) assert(cabin_journal_append(&j, &payload, sizeof(payload), &created) == CABIN_JOURNAL_READ_ONLY);
        base.budget = -1; assert(mount(&j, &base) == CABIN_JOURNAL_OK);
        cabin_journal_record_t retained; assert(cabin_journal_read(&j, first.sequence, &retained) == CABIN_JOURNAL_OK);
        assert(value(&retained) == 10); unsigned n = count(&j, false); assert(n == 1 || n == 2);
        append(&j, 12); assert(count(&j, true) == n + 1);
    }
    for (int cut = 0; cut <= 4; ++cut) {
        memcpy(base.data, snapshot, base.size); base.budget = -1; assert(mount(&j, &base) == CABIN_JOURNAL_OK);
        base.budget = cut; cabin_journal_ack(&j, &first);
        base.budget = -1; assert(mount(&j, &base) == CABIN_JOURNAL_OK);
        assert(count(&j, false) == (cut < 4 ? 1u : 0u));
        assert(cabin_journal_ack(&j, &first) == CABIN_JOURNAL_OK); assert(count(&j, false) == 0);
    }
    free(snapshot); free(base.data); puts("PASS: 421 append and five acknowledgement byte-boundary power cuts; earlier committed records preserved");
}
static void rollover_cuts(bool metadata_rotation) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    unsigned existing = metadata_rotation ? 31 * 9 : 18;
    for (unsigned i = 1; i <= existing; ++i) append(&j, i);
    uint64_t before_loss = cabin_journal_stats(&j).loss_count;
    uint8_t *snapshot = malloc(nor.size); assert(snapshot); memcpy(snapshot, nor.data, nor.size);
    uint64_t writes_before = nor.changed; append(&j, existing + 1); uint64_t bytes = nor.changed - writes_before;
    for (uint64_t cut = 0; cut <= bytes; ++cut) {
        memcpy(nor.data, snapshot, nor.size); nor.budget = -1;
        assert(mount(&j, &nor) == CABIN_JOURNAL_OK); nor.budget = (int64_t)cut;
        unsigned payload = existing + 1; cabin_journal_record_t created;
        cabin_journal_append(&j, &payload, sizeof(payload), &created);
        nor.budget = -1; cabin_journal_result_t mounted = mount(&j, &nor);
        if (mounted != CABIN_JOURNAL_OK) fprintf(stderr, "rollover mode=%d cut=%" PRIu64 " result=%d\n", metadata_rotation, cut, mounted);
        assert(mounted == CABIN_JOURNAL_OK);
        cabin_journal_stats_t stats = cabin_journal_stats(&j);
        assert(stats.loss_count == before_loss || stats.loss_count == before_loss + 9);
        for (unsigned v = existing - 8; v <= existing; ++v) {
            cabin_journal_record_t retained; assert(cabin_journal_read(&j, v, &retained) == CABIN_JOURNAL_OK); assert(value(&retained) == v);
        }
        unsigned n = count(&j, false); assert(n == 18 || n == 9 || n == 10);
        append(&j, existing + 2); count(&j, true);
        assert(cabin_journal_stats(&j).loss_count >= before_loss);
    }
    printf("PASS: %" PRIu64 " byte cuts through %s; loss checkpoint survives reboot, unaffected records preserved\n", bytes + 1,
           metadata_rotation ? "metadata rollover + sector reclamation" : "sector reclamation");
    free(snapshot); free(nor.data);
}
static void quarantine(void) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    for (unsigned i = 1; i <= 22; ++i) {
        cabin_journal_record_t record = append(&j, i);
        assert(cabin_journal_quarantine(&j, &record, 422) == CABIN_JOURNAL_OK);
        assert(cabin_journal_quarantine(&j, &record, 422) == CABIN_JOURNAL_OK);
    }
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(count(&j, false) == 0);
    cabin_journal_stats_t stats = cabin_journal_stats(&j);
    assert(stats.quarantine_depth == 13 && stats.quarantine_evicted == 9 && stats.loss_count == 0);
    uint64_t cursor = 0; cabin_journal_record_t record; unsigned n = 0;
    while (cabin_journal_quarantine_next(&j, &cursor, &record) == CABIN_JOURNAL_OK) {
        assert(record.reason == 422 && value(&record) >= 10); n++;
    }
    assert(n == 13); free(nor.data);
    puts("PASS: persistent quarantine copies, reason codes, separate eviction counter, no poisoned-head blockage");
}
static void quarantine_cuts(void) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    cabin_journal_record_t first = append(&j, 10); assert(cabin_journal_quarantine(&j, &first, 422) == CABIN_JOURNAL_OK);
    cabin_journal_record_t second = append(&j, 11);
    uint8_t *snapshot = malloc(nor.size); assert(snapshot); memcpy(snapshot, nor.data, nor.size);
    for (int cut = 0; cut <= 424; ++cut) {
        memcpy(nor.data, snapshot, nor.size); nor.budget = -1; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
        nor.budget = cut; cabin_journal_quarantine(&j, &second, 409);
        nor.budget = -1; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
        unsigned n = count(&j, false); assert(n == (cut >= 420 ? 0u : 1u));
        assert(cabin_journal_quarantine(&j, &second, 409) == CABIN_JOURNAL_OK);
        assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(count(&j, true) == 0);
    }
    free(snapshot); free(nor.data); puts("PASS: 425 quarantine byte cuts; copy commits before retry exclusion and reboot completes interrupted exclusion");
}
static void corrupt(void) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    cabin_journal_record_t record = append(&j, 1); nor.data[record.offset + 32] ^= 1;
    uint64_t changed = nor.changed;
    assert(mount(&j, &nor) == CABIN_JOURNAL_CORRUPT); assert(cabin_journal_stats(&j).read_only);
    assert(nor.changed == changed); free(nor.data);
    nor = memory(SMALL_SIZE); nor.data[1000] = 0;
    assert(mount(&j, &nor) == CABIN_JOURNAL_CORRUPT); assert(nor.changed == 0); free(nor.data);
    puts("PASS: committed-record corruption and unknown nonblank partitions fail closed without erasure");
}
static void loss_and_torn_metadata(void) {
    nor_t nor = memory(SMALL_SIZE); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    cabin_journal_record_t records[18];
    for (unsigned i = 0; i < 18; ++i) records[i] = append(&j, i + 1);
    assert(cabin_journal_ack(&j, &records[0]) == CABIN_JOURNAL_OK);
    assert(cabin_journal_ack(&j, &records[2]) == CABIN_JOURNAL_OK);
    assert(cabin_journal_ack(&j, &records[6]) == CABIN_JOURNAL_OK);
    append(&j, 19); assert(cabin_journal_stats(&j).loss_count == 6);
    assert(cabin_journal_stats(&j).oldest_sequence == 10);
    assert(cabin_journal_note_loss(&j, 7) == CABIN_JOURNAL_OK);
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(cabin_journal_stats(&j).loss_count == 13);
    /* Repeated cuts consume every ordinary metadata slot. The fixed rotation
     * marker is still available, so no successful record needs to be erased. */
    for (unsigned i = 0; i < 150; ++i) {
        nor.budget = 1; assert(cabin_journal_note_loss(&j, 1) == CABIN_JOURNAL_IO);
        nor.budget = -1; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
        assert(cabin_journal_stats(&j).loss_count == 13); assert(count(&j, false) == 10);
    }
    assert(cabin_journal_note_loss(&j, 2) == CABIN_JOURNAL_OK);
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(cabin_journal_stats(&j).loss_count == 15);
    free(nor.data); puts("PASS: mixed acknowledged/pending reclamation counts only lost history; external-loss checkpoint and 150 consecutive metadata cuts");
}
static void capacity(void) {
    nor_t nor = memory(0x9e0000); cabin_journal_t j; assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    for (unsigned i = 1; i <= 21600; ++i) append(&j, i);
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK); assert(count(&j, false) == 21600);
    assert(cabin_journal_stats(&j).loss_count == 0);
    unsigned capacity = cabin_journal_stats(&j).capacity;
    for (unsigned i = 21601; i <= capacity + 1; ++i) append(&j, i);
    assert(mount(&j, &nor) == CABIN_JOURNAL_OK);
    assert(count(&j, true) == capacity - 8); assert(cabin_journal_stats(&j).loss_count == 9);
    assert(cabin_journal_stats(&j).oldest_sequence == 10 && cabin_journal_stats(&j).newest_sequence == capacity + 1);
    printf("PASS: partition=%u bytes capacity=%u records; 72h*5 sensors/min=21600 records retained; full ring loses exactly oldest nine\n", nor.size, capacity);
    free(nor.data);
}
int main(void) {
    basic(); append_and_ack_cuts(); rollover_cuts(false); rollover_cuts(true);
    quarantine(); quarantine_cuts(); corrupt(); loss_and_torn_metadata(); capacity();
    puts("journal tests passed (host NOR simulation; no physical flash or power test)"); return 0;
}
