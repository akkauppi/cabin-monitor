#pragma once
#include <stdint.h>
#include "esp_err.h"
/* Waveshare ESP32-S3-RLCD-4.2, GPIO13 SDA / GPIO14 SCL, PCF85063A 0x51.
 * Initialize once before tasks start. Reads/writes are serialized internally.
 * No reset, oscillator-stop clearing, or calendar write happens on init/read. */
esp_err_t cabin_board_rtc_init(void);
/* Calendar/oscillator/control invalid => ESP_ERR_INVALID_STATE; transport
 * failures retain their IDF error. UTC seconds, never local time. */
esp_err_t cabin_board_rtc_read(int64_t *utc_seconds);
/* Only call with an accepted network synchronization anchor, never a fixed
 * boot date. A failed write leaves STOP asserted where possible, so partially
 * written calendar data is not later mistaken for a valid running clock. */
esp_err_t cabin_board_rtc_write_network(int64_t utc_seconds);
