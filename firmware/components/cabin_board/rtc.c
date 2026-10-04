/* SPDX-License-Identifier: MIT
 * Original board glue; see docs/time.md for primary-source register review. */
#include "cabin_rtc.h"
#include "cabin_time.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define RTC_ADDRESS 0x51
#define RTC_TIMEOUT_MS 100
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t rtc;
static SemaphoreHandle_t mutex;

esp_err_t cabin_board_rtc_init(void) {
    if (rtc)
        return ESP_OK;
    if (!mutex) {
        mutex = xSemaphoreCreateMutex();
        if (!mutex)
            return ESP_ERR_NO_MEM;
    }
    i2c_master_bus_config_t cfg = {.i2c_port = I2C_NUM_0,
                                   .sda_io_num = GPIO_NUM_13,
                                   .scl_io_num = GPIO_NUM_14,
                                   .clk_source = I2C_CLK_SRC_DEFAULT,
                                   .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = true};
    esp_err_t err = i2c_new_master_bus(&cfg, &bus);
    if (err != ESP_OK)
        return err;
    i2c_device_config_t device = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                  .device_address = RTC_ADDRESS,
                                  .scl_speed_hz = 100000};
    err = i2c_master_bus_add_device(bus, &device, &rtc);
    if (err != ESP_OK) {
        i2c_del_master_bus(bus);
        bus = NULL;
    }
    return err;
}

static esp_err_t read_clock(int64_t *utc) {
    /* One burst freezes all time counters during their read (datasheet 7.4). */
    uint8_t start = 0, control, data[7];
    esp_err_t err = i2c_master_transmit_receive(rtc, &start, 1, &control, 1, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        return err;
    start = 0x04;
    err = i2c_master_transmit_receive(rtc, &start, 1, data, sizeof data, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        return err;
    return cabin_rtc_decode(control, data, utc) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t cabin_board_rtc_read(int64_t *utc) {
    if (!utc)
        return ESP_ERR_INVALID_ARG;
    if (!rtc || !mutex)
        return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(RTC_TIMEOUT_MS)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t err = read_clock(utc);
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t cabin_board_rtc_write_network(int64_t utc) {
    uint8_t data[8] = {0x04};
    if (!cabin_rtc_encode(utc, data + 1))
        return ESP_ERR_INVALID_ARG;
    if (!rtc || !mutex)
        return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(RTC_TIMEOUT_MS)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    uint8_t start = 0, control;
    esp_err_t err = i2c_master_transmit_receive(rtc, &start, 1, &control, 1, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        goto done;
    /* Preserve crystal capacitance and correction interrupt setting. Remove
     * test/reset/12-hour bits; hold STOP until a complete UTC calendar is set. */
    uint8_t set_control[] = {0, (uint8_t)((control & 0x05) | 0x20)};
    err = i2c_master_transmit(rtc, set_control, sizeof set_control, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        goto done;
    err = i2c_master_transmit(rtc, data, sizeof data, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        goto done; /* Leave STOP asserted: never trust a partial calendar. */
    set_control[1] &= (uint8_t)~0x20;
    err = i2c_master_transmit(rtc, set_control, sizeof set_control, RTC_TIMEOUT_MS);
    if (err != ESP_OK)
        goto done;
    int64_t verified;
    err = read_clock(&verified); /* Includes OS check: failed oscillator is invalid. */
    if (err == ESP_OK && (verified < utc || verified - utc > 2))
        err = ESP_ERR_INVALID_STATE;
done:
    xSemaphoreGive(mutex);
    return err;
}
