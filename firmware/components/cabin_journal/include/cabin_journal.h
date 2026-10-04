#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CABIN_JOURNAL_SECTOR_SIZE 4096u
#define CABIN_JOURNAL_SLOT_SIZE 448u
#define CABIN_JOURNAL_SLOTS_PER_SECTOR 9u
#define CABIN_JOURNAL_PAYLOAD_MAX 384u
#define CABIN_JOURNAL_RESERVED_SECTORS 4u
#define CABIN_JOURNAL_FORMAT_VERSION 2u

/* Callbacks return zero on success. NOR: program only clears bits, erase sets FF.
 * Calls are synchronous. Serialize ALL calls through one owner task or mutex.
 * Any write/erase error requires reopening before another mutation. */
typedef struct {
    void *context;
    uint32_t size;
    int (*read)(void *, uint32_t offset, void *, size_t);
    int (*write)(void *, uint32_t offset, const void *, size_t);
    int (*erase)(void *, uint32_t offset, size_t);
} cabin_journal_io_t;

typedef enum {
    CABIN_JOURNAL_OK = 0,
    CABIN_JOURNAL_END = 1,
    CABIN_JOURNAL_IO = -1,
    CABIN_JOURNAL_CORRUPT = -2,
    CABIN_JOURNAL_ARGUMENT = -3,
    CABIN_JOURNAL_READ_ONLY = -4,
    CABIN_JOURNAL_NOT_FOUND = -5
} cabin_journal_result_t;

typedef struct {
    uint64_t sequence;
    uint32_t offset; /* Opaque handle; validate sequence again before mutation. */
    uint16_t size;
    uint32_t reason; /* Nonzero only for quarantine copies. */
    uint8_t payload[CABIN_JOURNAL_PAYLOAD_MAX];
} cabin_journal_record_t;

typedef struct {
    uint32_t capacity, depth, quarantine_depth, torn_slots;
    uint64_t loss_count, quarantine_evicted, oldest_sequence, newest_sequence;
    bool read_only;
} cabin_journal_stats_t;

/* Fixed RAM footprint, independent of partition size. Fields are internal. */
typedef struct {
    cabin_journal_io_t io;
    cabin_journal_stats_t stats;
    uint64_t epoch, next_generation, loss_count, quarantine_evicted, pending_generation;
    uint32_t pending_sector, meta_sector, meta_slot, data_sector, data_slot;
    uint32_t quarantine_sector, quarantine_slot;
    bool open, failed;
} cabin_journal_t;

cabin_journal_result_t cabin_journal_open(cabin_journal_t *, const cabin_journal_io_t *);
cabin_journal_result_t cabin_journal_append(cabin_journal_t *, const void *payload,
                                           size_t size, cabin_journal_record_t *created);
/* Cursor is a sequence (start at 0 forward, UINT64_MAX reverse). Returns only
 * unacknowledged/non-quarantined records. Cursor becomes the returned sequence.
 * Reverse iteration lets the caller select fresh records before old backlog. */
cabin_journal_result_t cabin_journal_next(cabin_journal_t *, uint64_t *cursor,
                                         bool newest_first, cabin_journal_record_t *);
cabin_journal_result_t cabin_journal_read(cabin_journal_t *, uint64_t sequence,
                                         cabin_journal_record_t *);
cabin_journal_result_t cabin_journal_ack(cabin_journal_t *, const cabin_journal_record_t *);
cabin_journal_result_t cabin_journal_quarantine(cabin_journal_t *,
                                               const cabin_journal_record_t *, uint32_t reason);
/* Persist an aggregate of known observations lost before reaching this journal.
 * If this returns IO, reopen and compare the persisted counter before retrying:
 * the checkpoint may have committed even when the callback reported failure. */
cabin_journal_result_t cabin_journal_note_loss(cabin_journal_t *, uint32_t count);
cabin_journal_result_t cabin_journal_quarantine_next(cabin_journal_t *, uint64_t *cursor,
                                                    cabin_journal_record_t *);
cabin_journal_stats_t cabin_journal_stats(const cabin_journal_t *);
const char *cabin_journal_error(cabin_journal_result_t);

#ifdef ESP_PLATFORM
/* The queue partition MUST be unencrypted: status programming clears bits in
 * place. Refuses encrypted partitions instead of violating encryption writes. */
cabin_journal_result_t cabin_journal_open_partition(cabin_journal_t *, const char *label);
#endif
