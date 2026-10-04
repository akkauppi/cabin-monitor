#pragma once
#include "cabin_journal.h"
#include "cabin_record.h"
#include "config.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#define CABIN_STORAGE_BATCH_MAX 10u

typedef struct {
    cabin_record_t records[CABIN_STORAGE_BATCH_MAX];
    uint64_t sequences[CABIN_STORAGE_BATCH_MAX];
    unsigned count;
    uint32_t depth;
    int64_t oldest_at; /* UTC seconds, or -1 if the oldest record has unknown time. */
} cabin_storage_batch_t;
typedef struct {
    uint32_t depth, capacity, quarantine_depth, torn_slots, volatile_records, pending_loss;
    uint64_t loss_count, quarantine_evicted;
    int64_t oldest_at;
    cabin_journal_result_t status;
    bool ready;
} cabin_storage_health_t;

/* Start once. Queue holds cabin_record_t; only this actor receives from it. */
esp_err_t cabin_storage_start(QueueHandle_t ingress);
/* Functions copy data through bounded queues. Timeout never leaves a pointer to
 * caller memory in the actor. Only call from tasks; no BLE callback or ISR. */
esp_err_t cabin_storage_batch(const cabin_config_t *, cabin_storage_batch_t *, TickType_t timeout);
esp_err_t cabin_storage_finish(const cabin_storage_batch_t *, uint16_t acknowledged,
                               uint16_t quarantined, const uint32_t reasons[CABIN_STORAGE_BATCH_MAX],
                               TickType_t timeout);
/* Nonblocking atomic accounting for records rejected by the acquisition queue. */
void cabin_storage_note_loss(unsigned count);
cabin_storage_health_t cabin_storage_health(void);
