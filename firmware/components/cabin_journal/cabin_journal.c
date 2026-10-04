#include "cabin_journal.h"
#include <limits.h>
#include <string.h>

#define META_MAGIC 0x324d4a43u
#define SECTOR_MAGIC 0x32534a43u
#define RECORD_MAGIC 0x32524a43u
#define VERSION 2u
#define COMMIT 0x434f4d54u
#define NONE UINT32_MAX
#define HEADER 64u
#define META_ENTRIES 63u
#define META_ROTATE (META_ENTRIES * HEADER)
#define PAYLOAD_OFFSET 32u
#define RECORD_COMMIT 416u
#define RECORD_ACK 420u
#define RECORD_QUARANTINE 424u
#define Q_FIRST 2u
#define DATA_FIRST 4u

static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t u64(const uint8_t *p) { return u32(p) | ((uint64_t)u32(p + 4) << 32); }
static void p32(uint8_t *p, uint32_t v) { for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static void p64(uint8_t *p, uint64_t v) { p32(p, (uint32_t)v); p32(p + 4, (uint32_t)(v >> 32)); }
static bool blank(const uint8_t *p, size_t n) { while (n--) if (*p++ != 255) return false; return true; }
static uint32_t crc_step(uint32_t crc, const uint8_t *p, size_t size) {
    while (size--) {
        crc ^= *p++;
        for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((0u - (crc & 1)) & 0xedb88320u);
    }
    return crc;
}
static uint32_t crc(const uint8_t *p, size_t size) { return ~crc_step(UINT32_MAX, p, size); }
static uint32_t record_crc(const uint8_t *p, size_t size) {
    uint32_t v = crc_step(UINT32_MAX, p, 16);
    v = crc_step(v, p + 20, 4);
    return ~crc_step(v, p + PAYLOAD_OFFSET, size);
}
static cabin_journal_result_t fail(cabin_journal_t *j, cabin_journal_result_t result) {
    j->failed = true; j->stats.read_only = true; return result;
}
static int rd(cabin_journal_t *j, uint32_t off, void *dst, size_t size) {
    if (off > j->io.size || size > j->io.size - off || j->io.read(j->io.context, off, dst, size)) {
        fail(j, CABIN_JOURNAL_IO); return -1;
    }
    return 0;
}
static int wr(cabin_journal_t *j, uint32_t off, const void *src, size_t size) {
    if (off > j->io.size || size > j->io.size - off || j->io.write(j->io.context, off, src, size)) {
        fail(j, CABIN_JOURNAL_IO); return -1;
    }
    return 0;
}
static int erase(cabin_journal_t *j, uint32_t sector) {
    if (sector >= j->io.size / CABIN_JOURNAL_SECTOR_SIZE ||
        j->io.erase(j->io.context, sector * CABIN_JOURNAL_SECTOR_SIZE, CABIN_JOURNAL_SECTOR_SIZE)) {
        fail(j, CABIN_JOURNAL_IO); return -1;
    }
    return 0;
}
static uint32_t record_offset(uint32_t sector, uint32_t slot) {
    return sector * CABIN_JOURNAL_SECTOR_SIZE + HEADER + slot * CABIN_JOURNAL_SLOT_SIZE;
}
static uint32_t data_sectors(const cabin_journal_t *j) { return j->io.size / CABIN_JOURNAL_SECTOR_SIZE - DATA_FIRST; }
static uint32_t sequence_offset(const cabin_journal_t *j, uint64_t seq) {
    uint64_t generation_index = (seq - 1) / CABIN_JOURNAL_SLOTS_PER_SECTOR;
    return record_offset(DATA_FIRST + (uint32_t)(generation_index % data_sectors(j)),
                         (uint32_t)((seq - 1) % CABIN_JOURNAL_SLOTS_PER_SECTOR));
}
static int put_commit(cabin_journal_t *j, uint32_t off) {
    uint8_t bytes[4]; p32(bytes, COMMIT); return wr(j, off, bytes, sizeof(bytes));
}
static int sector_header(cabin_journal_t *j, uint32_t sector, uint64_t generation) {
    uint8_t bytes[HEADER]; memset(bytes, 255, sizeof(bytes));
    p32(bytes, SECTOR_MAGIC); p32(bytes + 4, VERSION); p64(bytes + 8, generation);
    p32(bytes + 16, sector); p32(bytes + 56, crc(bytes, 56));
    uint32_t off = sector * CABIN_JOURNAL_SECTOR_SIZE;
    return wr(j, off, bytes, 60) || put_commit(j, off + 60) ? -1 : 0;
}
/* 0 blank, 1 valid, -1 IO, -2 corruption. */
static int get_sector(cabin_journal_t *j, uint32_t sector, uint64_t *generation) {
    uint8_t bytes[HEADER];
    if (rd(j, sector * CABIN_JOURNAL_SECTOR_SIZE, bytes, sizeof(bytes))) return -1;
    if (blank(bytes, sizeof(bytes))) { *generation = 0; return 0; }
    if (u32(bytes) != SECTOR_MAGIC || u32(bytes + 4) != VERSION || u32(bytes + 16) != sector ||
        u32(bytes + 60) != COMMIT || u32(bytes + 56) != crc(bytes, 56) || !u64(bytes + 8)) return -2;
    *generation = u64(bytes + 8); return 1;
}
static void encode_meta(const cabin_journal_t *j, uint8_t *b, uint64_t epoch) {
    memset(b, 255, HEADER); p32(b, META_MAGIC); p32(b + 4, VERSION); p64(b + 8, epoch);
    p64(b + 16, j->next_generation); p64(b + 24, j->loss_count); p64(b + 32, j->quarantine_evicted);
    p64(b + 40, j->pending_generation); p32(b + 48, j->pending_sector); p32(b + 52, j->io.size);
    p32(b + 56, crc(b, 56));
}
static int persist_meta(cabin_journal_t *j) {
    uint8_t bytes[HEADER];
    if (j->epoch == UINT64_MAX) { fail(j, CABIN_JOURNAL_CORRUPT); return -1; }
    encode_meta(j, bytes, j->epoch + 1);
    uint32_t sector = j->meta_sector, slot = j->meta_slot;
    if (slot >= META_ENTRIES) {
        /* The separate fixed rotate marker remains available even after every
         * ordinary entry was consumed by interrupted writes. Any programmed bit
         * means this sector authorized erasing the other metadata sector. */
        const uint8_t zero[4] = {0};
        if (wr(j, sector * CABIN_JOURNAL_SECTOR_SIZE + META_ROTATE, zero, sizeof(zero))) return -1;
        sector ^= 1u; slot = 0;
        if (erase(j, sector)) return -1;
    }
    uint32_t offset = sector * CABIN_JOURNAL_SECTOR_SIZE + slot * HEADER;
    if (wr(j, offset, bytes, 60) || put_commit(j, offset + 60)) return -1;
    j->epoch++; j->meta_sector = sector; j->meta_slot = slot + 1;
    return 0;
}
static int recover_pending(cabin_journal_t *j) {
    if (j->pending_sector == NONE) return 0;
    if (j->pending_sector < Q_FIRST || j->pending_sector >= j->io.size / CABIN_JOURNAL_SECTOR_SIZE ||
        !j->pending_generation) { fail(j, CABIN_JOURNAL_CORRUPT); return -1; }
    if (erase(j, j->pending_sector) || sector_header(j, j->pending_sector, j->pending_generation)) return -1;
    j->pending_sector = NONE; j->pending_generation = 0;
    return persist_meta(j);
}
/* 0 blank, 1 committed, 2 interrupted append, -1 IO, -2 corrupt committed. */
static int get_record(cabin_journal_t *j, uint32_t offset, cabin_journal_record_t *out,
                      bool *acknowledged, bool *quarantined) {
    uint8_t bytes[CABIN_JOURNAL_SLOT_SIZE];
    if (rd(j, offset, bytes, sizeof(bytes))) return -1;
    if (blank(bytes, sizeof(bytes))) return 0;
    if (u32(bytes + RECORD_COMMIT) != COMMIT) return 2;
    uint16_t size = (uint16_t)(bytes[6] | ((uint16_t)bytes[7] << 8));
    if (u32(bytes) != RECORD_MAGIC || bytes[4] != VERSION || bytes[5] != 0 || !size ||
        size > CABIN_JOURNAL_PAYLOAD_MAX || !u64(bytes + 8) || u32(bytes + 16) != record_crc(bytes, size)) return -2;
    if (out) {
        memset(out, 0, sizeof(*out)); out->sequence = u64(bytes + 8); out->offset = offset;
        out->size = size; out->reason = u32(bytes + 20); memcpy(out->payload, bytes + PAYLOAD_OFFSET, size);
    }
    if (acknowledged) *acknowledged = u32(bytes + RECORD_ACK) == 0;
    if (quarantined) *quarantined = u32(bytes + RECORD_QUARANTINE) == 0;
    return 1;
}
static int put_record(cabin_journal_t *j, uint32_t off, uint64_t seq, const void *payload,
                      size_t size, uint32_t reason, cabin_journal_record_t *out) {
    uint8_t bytes[CABIN_JOURNAL_SLOT_SIZE]; memset(bytes, 255, sizeof(bytes));
    p32(bytes, RECORD_MAGIC); bytes[4] = VERSION; bytes[5] = 0; bytes[6] = (uint8_t)size; bytes[7] = (uint8_t)(size >> 8);
    p64(bytes + 8, seq); p32(bytes + 20, reason); memcpy(bytes + PAYLOAD_OFFSET, payload, size);
    p32(bytes + 16, record_crc(bytes, size));
    if (wr(j, off, bytes, RECORD_COMMIT) || put_commit(j, off + RECORD_COMMIT)) return -1;
    if (out) {
        memset(out, 0, sizeof(*out)); out->sequence = seq; out->offset = off;
        out->size = (uint16_t)size; out->reason = reason; memcpy(out->payload, payload, size);
    }
    return 0;
}
static int count_sector(cabin_journal_t *j, uint32_t sector, uint32_t *pending, uint32_t *torn, uint32_t *committed) {
    *pending = *torn = *committed = 0;
    for (uint32_t slot = 0; slot < CABIN_JOURNAL_SLOTS_PER_SECTOR; ++slot) {
        bool ack = false, quarantined = false;
        int result = get_record(j, record_offset(sector, slot), NULL, &ack, &quarantined);
        if (result < 0) { if (result == -2) fail(j, CABIN_JOURNAL_CORRUPT); return -1; }
        if (result == 2) ++*torn;
        if (result == 1) { ++*committed; if (!ack && !quarantined) ++*pending; }
    }
    return 0;
}
static int refresh_bounds(cabin_journal_t *j) {
    if (!j->stats.depth) { j->stats.oldest_sequence = j->stats.newest_sequence = 0; return 0; }
    cabin_journal_record_t record;
    uint64_t cursor = j->stats.oldest_sequence ? j->stats.oldest_sequence - 1 : 0;
    if (cabin_journal_next(j, &cursor, false, &record) != CABIN_JOURNAL_OK) return -1;
    j->stats.oldest_sequence = record.sequence;
    cursor = j->stats.newest_sequence ? j->stats.newest_sequence + 1 : UINT64_MAX;
    if (cabin_journal_next(j, &cursor, true, &record) != CABIN_JOURNAL_OK) return -1;
    j->stats.newest_sequence = record.sequence;
    return 0;
}
static int prepare_sector(cabin_journal_t *j, uint32_t sector, uint64_t generation, bool quarantine) {
    uint32_t pending, torn, committed;
    if (count_sector(j, sector, &pending, &torn, &committed)) return -1;
    if ((quarantine && UINT64_MAX - j->quarantine_evicted < committed) ||
        (!quarantine && UINT64_MAX - j->loss_count < pending)) {
        fail(j, CABIN_JOURNAL_CORRUPT); return -1;
    }
    if (quarantine) j->quarantine_evicted += committed;
    else j->loss_count += pending;
    j->pending_sector = sector; j->pending_generation = generation;
    if (!quarantine) j->next_generation = generation + 1;
    /* This checkpoint makes deliberate oldest-history loss visible BEFORE erase. */
    if (persist_meta(j) || recover_pending(j)) return -1;
    if (quarantine) j->stats.quarantine_depth -= committed;
    else { j->stats.depth -= pending; j->stats.torn_slots -= torn; }
    j->stats.loss_count = j->loss_count; j->stats.quarantine_evicted = j->quarantine_evicted;
    return 0;
}
static int partition_is_blank(cabin_journal_t *j) {
    uint8_t bytes[512];
    for (uint32_t off = 0; off < j->io.size; off += sizeof(bytes)) {
        if (rd(j, off, bytes, sizeof(bytes))) return -1;
        if (!blank(bytes, sizeof(bytes))) return 0;
    }
    return 1;
}
static cabin_journal_result_t load_meta(cabin_journal_t *j) {
    uint8_t best[HEADER] = {0}, bytes[HEADER]; bool bad[2] = {false, false};
    uint64_t epoch = 0; uint32_t best_sector = 0, used[2] = {0, 0};
    for (uint32_t sector = 0; sector < 2; ++sector) {
        for (uint32_t slot = 0; slot < META_ENTRIES; ++slot) {
            if (rd(j, sector * CABIN_JOURNAL_SECTOR_SIZE + slot * HEADER, bytes, sizeof(bytes))) return CABIN_JOURNAL_IO;
            if (blank(bytes, sizeof(bytes))) continue;
            used[sector] = slot + 1;
            if (u32(bytes + 60) != COMMIT) continue;
            if (u32(bytes) != META_MAGIC || u32(bytes + 4) != VERSION ||
                u32(bytes + 56) != crc(bytes, 56) || u32(bytes + 52) != j->io.size || !u64(bytes + 8)) {
                bad[sector] = true; continue;
            }
            if (u64(bytes + 8) > epoch) { epoch = u64(bytes + 8); best_sector = sector; memcpy(best, bytes, sizeof(best)); }
        }
    }
    if (!epoch) {
        int erased = partition_is_blank(j);
        if (erased < 0) return CABIN_JOURNAL_IO;
        if (!erased) return fail(j, CABIN_JOURNAL_CORRUPT);
        j->next_generation = 1; j->pending_sector = NONE;
        return persist_meta(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
    }
    uint8_t rotate[4];
    if (rd(j, best_sector * CABIN_JOURNAL_SECTOR_SIZE + META_ROTATE, rotate, sizeof(rotate))) return CABIN_JOURNAL_IO;
    bool rotating = !blank(rotate, sizeof(rotate));
    if (bad[best_sector] || (bad[best_sector ^ 1u] && !rotating)) return fail(j, CABIN_JOURNAL_CORRUPT);
    j->epoch = epoch; j->meta_sector = best_sector; j->meta_slot = used[best_sector];
    j->next_generation = u64(best + 16); j->loss_count = u64(best + 24); j->quarantine_evicted = u64(best + 32);
    j->pending_generation = u64(best + 40); j->pending_sector = u32(best + 48);
    if (!j->next_generation || j->next_generation > UINT64_MAX / CABIN_JOURNAL_SLOTS_PER_SECTOR)
        return fail(j, CABIN_JOURNAL_CORRUPT);
    if (rotating) { j->meta_slot = META_ENTRIES; if (persist_meta(j)) return CABIN_JOURNAL_IO; }
    return recover_pending(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}

cabin_journal_result_t cabin_journal_open(cabin_journal_t *j, const cabin_journal_io_t *io) {
    if (!j || !io || !io->read || !io->write || !io->erase || io->size % CABIN_JOURNAL_SECTOR_SIZE ||
        io->size < 6 * CABIN_JOURNAL_SECTOR_SIZE) return CABIN_JOURNAL_ARGUMENT;
    memset(j, 0, sizeof(*j)); j->io = *io; j->data_sector = NONE; j->quarantine_sector = NONE;
    j->stats.capacity = data_sectors(j) * CABIN_JOURNAL_SLOTS_PER_SECTOR;
    cabin_journal_result_t result = load_meta(j);
    if (result != CABIN_JOURNAL_OK) return result;
    uint64_t newest_data_generation = 0, newest_q_generation = 0;
    for (uint32_t sector = Q_FIRST; sector < io->size / CABIN_JOURNAL_SECTOR_SIZE; ++sector) {
        uint64_t generation; int header = get_sector(j, sector, &generation);
        if (header < 0) return fail(j, header == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
        bool q = sector < DATA_FIRST;
        uint32_t used = 0;
        for (uint32_t slot = 0; slot < CABIN_JOURNAL_SLOTS_PER_SECTOR; ++slot) {
            cabin_journal_record_t record; bool ack = false, quarantined = false;
            int r = get_record(j, record_offset(sector, slot), &record, &ack, &quarantined);
            if (r < 0) return fail(j, r == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
            if (r && !header) return fail(j, CABIN_JOURNAL_CORRUPT);
            if (r) used = slot + 1;
            if (r == 2) { if (!q) j->stats.torn_slots++; continue; }
            if (r != 1) continue;
            if (q) {
                if (!record.reason) return fail(j, CABIN_JOURNAL_CORRUPT);
                j->stats.quarantine_depth++; continue;
            }
            if (generation >= j->next_generation || record.sequence != (generation - 1) * CABIN_JOURNAL_SLOTS_PER_SECTOR + slot + 1 ||
                sequence_offset(j, record.sequence) != record.offset || record.reason != 0) return fail(j, CABIN_JOURNAL_CORRUPT);
            if (!ack && !quarantined) {
                j->stats.depth++;
                if (!j->stats.oldest_sequence || record.sequence < j->stats.oldest_sequence) j->stats.oldest_sequence = record.sequence;
                if (record.sequence > j->stats.newest_sequence) j->stats.newest_sequence = record.sequence;
            }
        }
        if (q && generation > newest_q_generation) {
            newest_q_generation = generation; j->quarantine_sector = sector; j->quarantine_slot = used;
        }
        if (!q && generation > newest_data_generation) {
            newest_data_generation = generation; j->data_sector = sector; j->data_slot = used;
        }
    }
    j->stats.loss_count = j->loss_count; j->stats.quarantine_evicted = j->quarantine_evicted; j->open = true;
    /* A quarantine copy commits before the original is excluded from retries.
     * Finish that second step after a power cut, provided its handle still exists. */
    for (uint32_t sector = Q_FIRST; sector < DATA_FIRST; ++sector) {
        for (uint32_t slot = 0; slot < CABIN_JOURNAL_SLOTS_PER_SECTOR; ++slot) {
            cabin_journal_record_t copy, original; bool ack, quarantined;
            int r = get_record(j, record_offset(sector, slot), &copy, NULL, NULL);
            if (r != 1) continue;
            r = get_record(j, sequence_offset(j, copy.sequence), &original, &ack, &quarantined);
            if (r == 1 && original.sequence == copy.sequence && !ack && !quarantined) {
                if (original.size != copy.size || memcmp(original.payload, copy.payload, original.size))
                    return fail(j, CABIN_JOURNAL_CORRUPT);
                const uint8_t zero[4] = {0};
                if (wr(j, original.offset + RECORD_QUARANTINE, zero, sizeof(zero))) return CABIN_JOURNAL_IO;
                j->stats.depth--;
            }
        }
    }
    return refresh_bounds(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}

cabin_journal_result_t cabin_journal_append(cabin_journal_t *j, const void *payload, size_t size,
                                           cabin_journal_record_t *created) {
    if (!j || !j->open || !payload || !size || size > CABIN_JOURNAL_PAYLOAD_MAX) return CABIN_JOURNAL_ARGUMENT;
    if (j->failed) return CABIN_JOURNAL_READ_ONLY;
    if (j->data_sector == NONE || j->data_slot == CABIN_JOURNAL_SLOTS_PER_SECTOR) {
        uint64_t generation = j->next_generation;
        if (generation >= UINT64_MAX / CABIN_JOURNAL_SLOTS_PER_SECTOR) return fail(j, CABIN_JOURNAL_CORRUPT);
        uint32_t sector = DATA_FIRST + (uint32_t)((generation - 1) % data_sectors(j));
        if (prepare_sector(j, sector, generation, false)) return CABIN_JOURNAL_IO;
        j->data_sector = sector; j->data_slot = 0;
    }
    uint64_t sequence = (j->next_generation - 2) * CABIN_JOURNAL_SLOTS_PER_SECTOR + j->data_slot + 1;
    if (put_record(j, record_offset(j->data_sector, j->data_slot), sequence, payload, size, 0, created)) return CABIN_JOURNAL_IO;
    j->data_slot++; j->stats.depth++;
    if (j->stats.depth == 1) j->stats.oldest_sequence = sequence;
    j->stats.newest_sequence = sequence;
    return refresh_bounds(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}

cabin_journal_result_t cabin_journal_read(cabin_journal_t *j, uint64_t sequence, cabin_journal_record_t *record) {
    if (!j || !j->open || !sequence || !record) return CABIN_JOURNAL_ARGUMENT;
    int result = get_record(j, sequence_offset(j, sequence), record, NULL, NULL);
    if (result < 0) return fail(j, result == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
    if (result != 1 || record->sequence != sequence) return CABIN_JOURNAL_NOT_FOUND;
    return CABIN_JOURNAL_OK;
}
cabin_journal_result_t cabin_journal_next(cabin_journal_t *j, uint64_t *cursor, bool reverse,
                                         cabin_journal_record_t *record) {
    if (!j || !j->open || !cursor || !record) return CABIN_JOURNAL_ARGUMENT;
    if (!j->stats.depth) return CABIN_JOURNAL_END;
    uint64_t upper = (j->next_generation - 1) * CABIN_JOURNAL_SLOTS_PER_SECTOR;
    uint64_t lower = upper >= j->stats.capacity ? upper - j->stats.capacity + 1 : 1;
    uint64_t seq;
    if (reverse) {
        if (*cursor <= lower) return CABIN_JOURNAL_END;
        seq = *cursor - 1; if (seq > upper) seq = upper;
    } else {
        if (*cursor >= upper) return CABIN_JOURNAL_END;
        seq = *cursor + 1; if (seq < lower) seq = lower;
    }
    while (seq >= lower && seq <= upper) {
        bool ack = false, quarantined = false;
        int result = get_record(j, sequence_offset(j, seq), record, &ack, &quarantined);
        if (result < 0) return fail(j, result == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
        if (result == 1 && record->sequence == seq && !ack && !quarantined) { *cursor = seq; return CABIN_JOURNAL_OK; }
        if (reverse) { if (seq == lower) break; --seq; } else ++seq;
    }
    return CABIN_JOURNAL_END;
}
static cabin_journal_result_t handle_record(cabin_journal_t *j, const cabin_journal_record_t *handle,
                                           cabin_journal_record_t *actual, bool *ack, bool *quarantined) {
    if (!j || !j->open || !handle || !handle->sequence || handle->offset != sequence_offset(j, handle->sequence))
        return CABIN_JOURNAL_ARGUMENT;
    if (j->failed) return CABIN_JOURNAL_READ_ONLY;
    int r = get_record(j, handle->offset, actual, ack, quarantined);
    if (r < 0) return fail(j, r == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
    if (r != 1 || actual->sequence != handle->sequence || actual->size != handle->size ||
        memcmp(actual->payload, handle->payload, actual->size)) return CABIN_JOURNAL_NOT_FOUND;
    return CABIN_JOURNAL_OK;
}
cabin_journal_result_t cabin_journal_ack(cabin_journal_t *j, const cabin_journal_record_t *handle) {
    cabin_journal_record_t actual; bool ack, quarantined;
    cabin_journal_result_t result = handle_record(j, handle, &actual, &ack, &quarantined);
    if (result != CABIN_JOURNAL_OK) return result;
    if (ack || quarantined) return CABIN_JOURNAL_OK;
    const uint8_t zero[4] = {0};
    if (wr(j, handle->offset + RECORD_ACK, zero, sizeof(zero))) return CABIN_JOURNAL_IO;
    j->stats.depth--; return refresh_bounds(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}
cabin_journal_result_t cabin_journal_quarantine_next(cabin_journal_t *j, uint64_t *cursor,
                                                    cabin_journal_record_t *record) {
    if (!j || !j->open || !cursor || !record) return CABIN_JOURNAL_ARGUMENT;
    uint64_t best = UINT64_MAX;
    for (uint32_t sector = Q_FIRST; sector < DATA_FIRST; ++sector) {
        for (uint32_t slot = 0; slot < CABIN_JOURNAL_SLOTS_PER_SECTOR; ++slot) {
            cabin_journal_record_t candidate;
            int r = get_record(j, record_offset(sector, slot), &candidate, NULL, NULL);
            if (r < 0) return fail(j, r == -1 ? CABIN_JOURNAL_IO : CABIN_JOURNAL_CORRUPT);
            if (r == 1 && candidate.sequence > *cursor && candidate.sequence < best) { best = candidate.sequence; *record = candidate; }
        }
    }
    if (best == UINT64_MAX) return CABIN_JOURNAL_END;
    *cursor = best; return CABIN_JOURNAL_OK;
}
cabin_journal_result_t cabin_journal_quarantine(cabin_journal_t *j, const cabin_journal_record_t *handle, uint32_t reason) {
    if (!reason) return CABIN_JOURNAL_ARGUMENT;
    cabin_journal_record_t actual; bool ack, quarantined;
    cabin_journal_result_t result = handle_record(j, handle, &actual, &ack, &quarantined);
    if (result != CABIN_JOURNAL_OK) return result;
    if (ack || quarantined) return CABIN_JOURNAL_OK;
    if (j->quarantine_sector == NONE || j->quarantine_slot == CABIN_JOURNAL_SLOTS_PER_SECTOR) {
        uint64_t generation = 1;
        if (j->quarantine_sector != NONE && get_sector(j, j->quarantine_sector, &generation) != 1)
            return fail(j, CABIN_JOURNAL_CORRUPT);
        if (j->quarantine_sector != NONE) ++generation;
        uint32_t sector = j->quarantine_sector == Q_FIRST ? Q_FIRST + 1 : Q_FIRST;
        if (prepare_sector(j, sector, generation, true)) return CABIN_JOURNAL_IO;
        j->quarantine_sector = sector; j->quarantine_slot = 0;
    }
    if (put_record(j, record_offset(j->quarantine_sector, j->quarantine_slot), handle->sequence,
                   actual.payload, actual.size, reason, NULL)) return CABIN_JOURNAL_IO;
    j->quarantine_slot++; j->stats.quarantine_depth++;
    const uint8_t zero[4] = {0};
    if (wr(j, handle->offset + RECORD_QUARANTINE, zero, sizeof(zero))) return CABIN_JOURNAL_IO;
    j->stats.depth--; return refresh_bounds(j) ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}
cabin_journal_result_t cabin_journal_note_loss(cabin_journal_t *j, uint32_t count) {
    if (!j || !j->open) return CABIN_JOURNAL_ARGUMENT;
    if (j->failed) return CABIN_JOURNAL_READ_ONLY;
    if (!count) return CABIN_JOURNAL_OK;
    if (UINT64_MAX - j->loss_count < count) return fail(j, CABIN_JOURNAL_CORRUPT);
    j->loss_count += count;
    if (persist_meta(j)) return CABIN_JOURNAL_IO;
    j->stats.loss_count = j->loss_count;
    return CABIN_JOURNAL_OK;
}
cabin_journal_stats_t cabin_journal_stats(const cabin_journal_t *j) {
    cabin_journal_stats_t empty = {0}; return j ? j->stats : empty;
}
const char *cabin_journal_error(cabin_journal_result_t result) {
    switch (result) {
        case CABIN_JOURNAL_OK: return "ok";
        case CABIN_JOURNAL_END: return "end";
        case CABIN_JOURNAL_IO: return "storage_io_reopen_required";
        case CABIN_JOURNAL_CORRUPT: return "storage_corrupt_read_only";
        case CABIN_JOURNAL_ARGUMENT: return "invalid_storage_argument";
        case CABIN_JOURNAL_READ_ONLY: return "storage_read_only";
        case CABIN_JOURNAL_NOT_FOUND: return "record_not_found";
        default: return "unknown_storage_error";
    }
}
