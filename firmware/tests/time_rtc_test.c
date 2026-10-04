#include "cabin_rtc.h"
#include "cabin_time.h"
#include "driver/i2c_master.h"
#include "freertos/semphr.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t registers[18];
static unsigned operations, fail_operation, partial_bytes;
static int fake_bus, fake_device, fake_mutex;
static bool locked, refuse_lock;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &fake_mutex; }
int xSemaphoreTake(SemaphoreHandle_t mutex, unsigned wait) {
    assert(mutex == &fake_mutex && !locked && wait == 100);
    if (refuse_lock)
        return 0;
    locked = true;
    return 1;
}
int xSemaphoreGive(SemaphoreHandle_t mutex) {
    assert(mutex == &fake_mutex && locked);
    locked = false;
    return 1;
}
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *bus) {
    assert(cfg->sda_io_num == 13 && cfg->scl_io_num == 14);
    *bus = &fake_bus;
    return ESP_OK;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus) {
    assert(bus == &fake_bus);
    return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *cfg,
                                    i2c_master_dev_handle_t *device) {
    assert(bus == &fake_bus && cfg->device_address == 0x51 && cfg->scl_speed_hz == 100000);
    *device = &fake_device;
    return ESP_OK;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t dev, const uint8_t *bytes, size_t count,
                              int timeout) {
    assert(locked && dev == &fake_device && count >= 2 && timeout == 100);
    assert((size_t)bytes[0] + count - 1 <= sizeof registers);
    bool fail = ++operations == fail_operation;
    size_t written = fail ? (partial_bytes < count - 1 ? partial_bytes : count - 1) : count - 1;
    if (bytes[0] == 4)
        assert(registers[0] & 0x20); /* Calendar writes always happen under STOP. */
    memcpy(registers + bytes[0], bytes + 1, written);
    return fail ? ESP_ERR_TIMEOUT : ESP_OK;
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t dev, const uint8_t *request,
                                      size_t request_count, uint8_t *out, size_t out_count,
                                      int timeout) {
    assert(locked && dev == &fake_device && request_count == 1 && timeout == 100);
    assert((size_t)request[0] + out_count <= sizeof registers);
    if (++operations == fail_operation)
        return ESP_ERR_TIMEOUT;
    if (request[0] == 4)
        assert(out_count == 7); /* Calendar read is one coherent burst. */
    memcpy(out, registers + request[0], out_count);
    return ESP_OK;
}
static void reset_fixture(void) {
    memset(registers, 0, sizeof registers);
    registers[0] = 1; /* Preserve crystal capacitor selection. */
    assert(cabin_rtc_encode(INT64_C(1790944496), registers + 4));
    operations = fail_operation = partial_bytes = 0;
    refuse_lock = false;
    assert(!locked);
}
int main(void) {
    int64_t utc = 123;
    assert(cabin_board_rtc_read(&utc) == ESP_ERR_INVALID_STATE);
    reset_fixture();
    assert(cabin_board_rtc_init() == ESP_OK && operations == 0);
    assert(cabin_board_rtc_init() == ESP_OK && operations == 0);
    assert(cabin_board_rtc_read(&utc) == ESP_OK && utc == INT64_C(1790944496));
    assert(operations == 2 && registers[0] == 1);
    registers[4] |= 0x80;
    assert(cabin_board_rtc_read(&utc) == ESP_ERR_INVALID_STATE);
    assert(registers[4] & 0x80); /* Reading never clears oscillator-stop evidence. */
    assert(cabin_board_rtc_write_network(INT64_C(1790944496) + 3600) == ESP_OK);
    assert(registers[0] == 1 && !(registers[4] & 0x80));
    assert(cabin_board_rtc_read(&utc) == ESP_OK && utc == INT64_C(1790944496) + 3600);
    assert(cabin_board_rtc_write_network(0) == ESP_ERR_INVALID_ARG);
    assert(cabin_board_rtc_read(NULL) == ESP_ERR_INVALID_ARG);
    for (unsigned fail = 1; fail <= 6; ++fail) {
        reset_fixture();
        fail_operation = fail;
        assert(cabin_board_rtc_write_network(INT64_C(1790944496) + 3600) == ESP_ERR_TIMEOUT);
        assert(!locked);
        if (fail == 3 || fail == 4)
            assert(registers[0] & 0x20);
    }
    for (unsigned partial = 1; partial <= 7; ++partial) {
        reset_fixture();
        fail_operation = 3;
        partial_bytes = partial;
        assert(cabin_board_rtc_write_network(INT64_C(1893553445)) == ESP_ERR_TIMEOUT);
        assert(cabin_board_rtc_read(&utc) == ESP_ERR_INVALID_STATE);
        assert(registers[0] & 0x20);
    }
    reset_fixture();
    refuse_lock = true;
    assert(cabin_board_rtc_read(&utc) == ESP_ERR_TIMEOUT);
    assert(cabin_board_rtc_write_network(INT64_C(1790944496)) == ESP_ERR_TIMEOUT);
    assert(operations == 0 && !locked);
    puts("PASS RTC transport model: read-only boot, coherent burst, bounded timeout, every write-step failure, partial calendar rejected");
    return 0;
}
