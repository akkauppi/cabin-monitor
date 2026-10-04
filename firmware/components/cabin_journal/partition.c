#include "cabin_journal.h"
#include "esp_partition.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static int partition_read(void *p, uint32_t offset, void *data, size_t size) {
    static unsigned read_calls;
    /* The storage actor subscribes to the task watchdog before opening. Boot
     * validation and sparse-queue iteration must let display/acquisition run. */
    if (++read_calls >= 128) {
        read_calls = 0;
        esp_task_wdt_reset();
        vTaskDelay(1);
    }
    return esp_partition_read(p, offset, data, size) == ESP_OK ? 0 : -1;
}
static int partition_write(void *p, uint32_t offset, const void *data, size_t size) {
    return esp_partition_write(p, offset, data, size) == ESP_OK ? 0 : -1;
}
static int partition_erase(void *p, uint32_t offset, size_t size) {
    return esp_partition_erase_range(p, offset, size) == ESP_OK ? 0 : -1;
}
cabin_journal_result_t cabin_journal_open_partition(cabin_journal_t *journal, const char *label) {
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!partition || partition->encrypted || partition->erase_size != CABIN_JOURNAL_SECTOR_SIZE)
        return CABIN_JOURNAL_ARGUMENT;
    cabin_journal_io_t io = {
        .context = (void *)partition, .size = partition->size,
        .read = partition_read, .write = partition_write, .erase = partition_erase
    };
    return cabin_journal_open(journal, &io);
}
