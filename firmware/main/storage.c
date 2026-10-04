#include "storage.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <limits.h>
#include <stdatomic.h>
#include <string.h>

#define COMMAND_BATCH 1u
#define COMMAND_FINISH 2u
#define DECODE_REJECTION 0xffff0001u
#define FRESH_SCAN_LIMIT 256u
static const char *TAG = "cabin_storage";
typedef struct {
    uint32_t request;
    unsigned kind, count, sensor_count;
    char sensor_ids[CABIN_MAX_SENSORS][13];
    uint64_t sequences[CABIN_STORAGE_BATCH_MAX];
    uint16_t acknowledged, quarantined;
    uint32_t reasons[CABIN_STORAGE_BATCH_MAX];
} command_t;
typedef struct {
    uint32_t request;
    esp_err_t result;
    cabin_storage_batch_t batch;
} reply_t;
static QueueHandle_t incoming, commands, replies;
static SemaphoreHandle_t client_lock;
static portMUX_TYPE health_lock = portMUX_INITIALIZER_UNLOCKED;
static cabin_storage_health_t published = {.status = CABIN_JOURNAL_IO, .oldest_at = -1};
static _Atomic unsigned lost_before_append;
static uint32_t client_request;
/* Static scratch space has one actor owner / one mutex-protected client owner. */
static reply_t actor_reply, client_reply;
static cabin_journal_t journal;
static uint64_t cached_oldest_sequence;
static int64_t cached_oldest_at = -1;
static uint64_t now_ms(void) { return (uint64_t)esp_timer_get_time() / 1000; }

void cabin_storage_note_loss(unsigned count) {
    unsigned old = atomic_load(&lost_before_append);
    for (;;) {
        unsigned next = UINT_MAX - old < count ? UINT_MAX : old + count;
        if (atomic_compare_exchange_weak(&lost_before_append, &old, next)) return;
    }
}
static void remove_reported_loss(unsigned count) {
    unsigned old = atomic_load(&lost_before_append);
    for (;;) {
        unsigned next = old >= count ? old - count : 0;
        if (atomic_compare_exchange_weak(&lost_before_append, &old, next)) return;
    }
}
cabin_storage_health_t cabin_storage_health(void) {
    cabin_storage_health_t copy;
    portENTER_CRITICAL(&health_lock); copy = published; portEXIT_CRITICAL(&health_lock);
    copy.pending_loss = atomic_load(&lost_before_append);
    return copy;
}
static int64_t oldest_time(void) {
    cabin_journal_stats_t stats = cabin_journal_stats(&journal);
    if (!stats.depth || !stats.oldest_sequence) return -1;
    if (cached_oldest_sequence == stats.oldest_sequence) return cached_oldest_at;
    cabin_journal_record_t stored; cabin_record_t decoded;
    if (cabin_journal_read(&journal, stats.oldest_sequence, &stored) != CABIN_JOURNAL_OK ||
        !cabin_record_decode(stored.payload, stored.size, &decoded)) return -1;
    cached_oldest_sequence = stats.oldest_sequence; cached_oldest_at = decoded.wall_start;
    return cached_oldest_at;
}
static void publish(cabin_journal_result_t status, bool pending) {
    cabin_journal_stats_t stats = cabin_journal_stats(&journal);
    cabin_storage_health_t next = {
        .depth = stats.depth, .capacity = stats.capacity, .quarantine_depth = stats.quarantine_depth,
        .torn_slots = stats.torn_slots, .volatile_records = (uint32_t)uxQueueMessagesWaiting(incoming) + (pending ? 1u : 0u),
        .pending_loss = atomic_load(&lost_before_append), .loss_count = stats.loss_count,
        .quarantine_evicted = stats.quarantine_evicted, .oldest_at = -1,
        .status = status, .ready = status == CABIN_JOURNAL_OK && !journal.failed
    };
    if (next.ready) {
        next.oldest_at = oldest_time();
        if (journal.failed) { next.status = CABIN_JOURNAL_IO; next.ready = false; }
    }
    portENTER_CRITICAL(&health_lock); published = next; portEXIT_CRITICAL(&health_lock);
}
static bool selected(const cabin_storage_batch_t *batch, uint64_t sequence) {
    for (unsigned i = 0; i < batch->count; ++i) if (batch->sequences[i] == sequence) return true;
    return false;
}
static cabin_journal_result_t decode_or_quarantine(const cabin_journal_record_t *stored, cabin_record_t *record) {
    if (cabin_record_decode(stored->payload, stored->size, record)) return CABIN_JOURNAL_OK;
    cabin_journal_result_t result = cabin_journal_quarantine(&journal, stored, DECODE_REJECTION);
    return result == CABIN_JOURNAL_OK ? CABIN_JOURNAL_NOT_FOUND : result;
}
static cabin_journal_result_t make_batch(const command_t *command, cabin_storage_batch_t *batch) {
    memset(batch, 0, sizeof(*batch)); batch->oldest_at = -1;
    bool found[CABIN_MAX_SENSORS] = {false}; unsigned matched = 0, scanned = 0;
    uint64_t cursor = UINT64_MAX; cabin_journal_record_t stored; cabin_record_t decoded;
    while (matched < command->sensor_count && scanned++ < FRESH_SCAN_LIMIT) {
        cabin_journal_result_t result = cabin_journal_next(&journal, &cursor, true, &stored);
        if (result == CABIN_JOURNAL_END) break;
        if (result != CABIN_JOURNAL_OK) return result;
        result = decode_or_quarantine(&stored, &decoded);
        if (result == CABIN_JOURNAL_NOT_FOUND) continue;
        if (result != CABIN_JOURNAL_OK) return result;
        /* A forced reconnect window can be empty immediately after a normal
         * window closed. It must not hide that preceding window's still-fresh
         * measurement behind the old backlog. Empty windows use history order. */
        if (!decoded.window.measurement_count) continue;
        for (unsigned i = 0; i < command->sensor_count; ++i) {
            if (!found[i] && strcmp(command->sensor_ids[i], decoded.sensor_id) == 0) {
                unsigned index = batch->count++;
                batch->records[index] = decoded; batch->sequences[index] = stored.sequence;
                found[i] = true; matched++; break;
            }
        }
        esp_task_wdt_reset();
    }
    cursor = 0; scanned = 0;
    while (batch->count < CABIN_STORAGE_BATCH_MAX && scanned++ < FRESH_SCAN_LIMIT) {
        cabin_journal_result_t result = cabin_journal_next(&journal, &cursor, false, &stored);
        if (result == CABIN_JOURNAL_END) break;
        if (result != CABIN_JOURNAL_OK) return result;
        if (selected(batch, stored.sequence)) continue;
        result = decode_or_quarantine(&stored, &decoded);
        if (result == CABIN_JOURNAL_NOT_FOUND) continue;
        if (result != CABIN_JOURNAL_OK) return result;
        unsigned index = batch->count++;
        batch->records[index] = decoded; batch->sequences[index] = stored.sequence;
        esp_task_wdt_reset();
    }
    batch->depth = cabin_journal_stats(&journal).depth; batch->oldest_at = oldest_time();
    return journal.failed ? CABIN_JOURNAL_IO : CABIN_JOURNAL_OK;
}
static cabin_journal_result_t finish_batch(const command_t *command) {
    for (unsigned i = 0; i < command->count; ++i) {
        bool ack = command->acknowledged & (1u << i), quarantine = command->quarantined & (1u << i);
        if (!ack && !quarantine) continue;
        cabin_journal_record_t record;
        cabin_journal_result_t result = cabin_journal_read(&journal, command->sequences[i], &record);
        /* Old handles may have been reclaimed while an upload was in flight. */
        if (result == CABIN_JOURNAL_NOT_FOUND) continue;
        if (result != CABIN_JOURNAL_OK) return result;
        if (ack) result = cabin_journal_ack(&journal, &record);
        else result = cabin_journal_quarantine(&journal, &record, command->reasons[i] ? command->reasons[i] : 1);
        if (result != CABIN_JOURNAL_OK) return result;
    }
    return CABIN_JOURNAL_OK;
}
static void storage_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    cabin_record_t pending_record; bool pending = false;
    cabin_journal_result_t status = CABIN_JOURNAL_IO;
    uint64_t reopen_at = 0, loss_baseline = 0; unsigned loss_attempt = 0;
    for (;;) {
        uint64_t now = now_ms();
        if (status == CABIN_JOURNAL_IO && now >= reopen_at) {
            cached_oldest_sequence = 0;
            status = cabin_journal_open_partition(&journal, "queue");
            reopen_at = now + 30000;
            if (status == CABIN_JOURNAL_OK && loss_attempt) {
                uint64_t actual = cabin_journal_stats(&journal).loss_count;
                uint64_t committed = actual > loss_baseline ? actual - loss_baseline : 0;
                remove_reported_loss(committed > loss_attempt ? loss_attempt : (unsigned)committed);
                loss_attempt = 0;
            }
            ESP_LOGI(TAG, "Journal %s", cabin_journal_error(status));
        }
        if (!pending && xQueueReceive(incoming, &pending_record, 0) == pdTRUE) pending = true;
        if (status == CABIN_JOURNAL_OK && pending) {
            uint8_t bytes[CABIN_RECORD_BYTES];
            if (!cabin_record_encode(&pending_record, bytes)) {
                cabin_storage_note_loss(1); pending = false;
                ESP_LOGE(TAG, "Observation could not be encoded; counted as lost");
            } else {
                status = cabin_journal_append(&journal, bytes, sizeof(bytes), NULL);
                if (status == CABIN_JOURNAL_OK) pending = false;
                else reopen_at = now_ms() + 30000;
            }
        }
        if (status == CABIN_JOURNAL_OK) {
            unsigned losses = atomic_load(&lost_before_append);
            if (losses) {
                loss_baseline = cabin_journal_stats(&journal).loss_count; loss_attempt = losses;
                status = cabin_journal_note_loss(&journal, losses);
                if (status == CABIN_JOURNAL_OK) { remove_reported_loss(losses); loss_attempt = 0; }
                else reopen_at = now_ms() + 30000;
            }
        }
        command_t command;
        bool have_command = xQueuePeek(commands, &command, 0) == pdTRUE;
        /* Acquisition may close several sensor windows together. Drain their
         * existing ingress before selecting fresh records, without blocking BLE. */
        if (have_command && command.kind == COMMAND_BATCH && status == CABIN_JOURNAL_OK &&
            (pending || uxQueueMessagesWaiting(incoming))) have_command = false;
        if (have_command && xQueueReceive(commands, &command, 0) == pdTRUE) {
            memset(&actor_reply, 0, sizeof(actor_reply)); actor_reply.request = command.request;
            actor_reply.result = ESP_ERR_INVALID_STATE;
            if (status == CABIN_JOURNAL_OK) {
                cabin_journal_result_t result = command.kind == COMMAND_BATCH ? make_batch(&command, &actor_reply.batch) : finish_batch(&command);
                actor_reply.result = result == CABIN_JOURNAL_OK ? ESP_OK : ESP_FAIL;
                if (result != CABIN_JOURNAL_OK) { status = result; reopen_at = now_ms() + 30000; }
            }
            /* A timed-out client must never block acquisition. It can safely retry. */
            if (xQueueSend(replies, &actor_reply, 0) != pdTRUE) {
                reply_t *discard = &actor_reply;
                /* Drop oldest response only; all mutations remain journaled. */
                xQueueReset(replies);
                xQueueSend(replies, discard, 0);
            }
        }
        publish(status, pending);
        if (journal.failed && status == CABIN_JOURNAL_OK) { status = CABIN_JOURNAL_IO; reopen_at = now_ms() + 30000; }
        esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(10));
    }
}
esp_err_t cabin_storage_start(QueueHandle_t ingress) {
    if (!ingress || incoming) return ESP_ERR_INVALID_STATE;
    commands = xQueueCreate(2, sizeof(command_t)); replies = xQueueCreate(2, sizeof(reply_t));
    client_lock = xSemaphoreCreateMutex();
    if (!commands || !replies || !client_lock) {
        if (commands) vQueueDelete(commands);
        if (replies) vQueueDelete(replies);
        if (client_lock) vSemaphoreDelete(client_lock);
        commands = replies = NULL; client_lock = NULL; return ESP_ERR_NO_MEM;
    }
    incoming = ingress;
    if (xTaskCreate(storage_task, "flash_journal", 12288, NULL, 4, NULL) != pdPASS) {
        vQueueDelete(commands); vQueueDelete(replies); vSemaphoreDelete(client_lock);
        incoming = commands = replies = NULL; client_lock = NULL; return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
static TickType_t remaining(TickType_t started, TickType_t timeout) {
    TickType_t elapsed = xTaskGetTickCount() - started; return elapsed >= timeout ? 0 : timeout - elapsed;
}
static esp_err_t request(command_t *command, cabin_storage_batch_t *batch, TickType_t timeout) {
    if (!commands || !client_lock) return ESP_ERR_INVALID_STATE;
    TickType_t started = xTaskGetTickCount();
    if (xSemaphoreTake(client_lock, timeout) != pdTRUE) return ESP_ERR_TIMEOUT;
    command->request = ++client_request;
    if (xQueueSend(commands, command, remaining(started, timeout)) != pdTRUE) {
        xSemaphoreGive(client_lock); return ESP_ERR_TIMEOUT;
    }
    esp_err_t result = ESP_ERR_TIMEOUT;
    while (xQueueReceive(replies, &client_reply, remaining(started, timeout)) == pdTRUE) {
        if (client_reply.request != command->request) continue;
        result = client_reply.result;
        if (result == ESP_OK && batch) *batch = client_reply.batch;
        break;
    }
    xSemaphoreGive(client_lock); return result;
}
esp_err_t cabin_storage_batch(const cabin_config_t *config, cabin_storage_batch_t *batch, TickType_t timeout) {
    if (!config || !batch || config->sensor_count > CABIN_MAX_SENSORS) return ESP_ERR_INVALID_ARG;
    command_t command = {.kind = COMMAND_BATCH, .sensor_count = config->sensor_count};
    for (unsigned i = 0; i < config->sensor_count; ++i) {
        memcpy(command.sensor_ids[i], config->sensors[i].id, 13); command.sensor_ids[i][12] = 0;
    }
    return request(&command, batch, timeout);
}
esp_err_t cabin_storage_finish(const cabin_storage_batch_t *batch, uint16_t acknowledged, uint16_t quarantined,
                               const uint32_t reasons[CABIN_STORAGE_BATCH_MAX], TickType_t timeout) {
    if (!batch || batch->count > CABIN_STORAGE_BATCH_MAX) return ESP_ERR_INVALID_ARG;
    command_t command = {.kind = COMMAND_FINISH, .count = batch->count, .acknowledged = acknowledged, .quarantined = quarantined};
    memcpy(command.sequences, batch->sequences, batch->count * sizeof(batch->sequences[0]));
    if (reasons) memcpy(command.reasons, reasons, batch->count * sizeof(reasons[0]));
    return request(&command, NULL, timeout);
}
