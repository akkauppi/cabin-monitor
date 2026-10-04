#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* Waveshare ESP32-S3-RLCD-4.2 only. See docs/hardware.md. */
esp_err_t cabin_board_init(void);
void cabin_board_clear(void);
void cabin_board_text(int x, int y, const char *text, int scale);
/* Black square in the cleared framebuffer, clipped to the display. */
void cabin_board_rect(int x, int y, unsigned width, unsigned height);
void cabin_board_square(int x, int y, unsigned side);
esp_err_t cabin_board_flush(void);
bool cabin_board_key_pressed(void);
/* Calibrated ADC voltage; -1 if calibration/read failed. No SOC estimation. */
int cabin_board_battery_mv(void);
