/* SPDX-License-Identifier: Apache-2.0
 * ST7305 initialization and pixel addressing adapted from Waveshare
 * ESP32-S3-RLCD-4.2, commit eb1f63427d735a22b9c30e22fa63ebddae1834d3,
 * 02_Example/ESP-IDF/11_U8G2_Test/components/port_bsp/display_bsp.cpp.
 * Modifications: C interface, bounded synchronous SPI, error propagation,
 * original small font, no PSRAM LUT/LVGL/audio; compile verification only.
 * See firmware/licenses/Waveshare-Apache-2.0.txt and NOTICE.
 */
#include "cabin_board.h"
#include "cabin_text.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <ctype.h>
#include <string.h>
#define DC 5
#define CS 40
#define CLK 11
#define MOSI 12
#define RST 41
#define KEY 18
#define AMP 46
static spi_device_handle_t spi;
static uint8_t pixels[15000];
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t calibration;
static esp_err_t send_bytes(bool data, const void *bytes, size_t length) {
    gpio_set_level(DC, data);
    spi_transaction_t t = {.length = length * 8, .tx_buffer = bytes};
    return spi_device_polling_transmit(spi, &t);
}
static esp_err_t cmd(uint8_t command, const uint8_t *bytes, size_t length) {
    esp_err_t e = send_bytes(false, &command, 1);
    return e == ESP_OK && length ? send_bytes(true, bytes, length) : e;
}
/* Exact official 400x300 landscape transfer layout. White = all bits set. */
static void pixel(int x, int y) {
    if (x < 0 || x >= 400 || y < 0 || y >= 300)
        return;
    unsigned iy = 299 - (unsigned)y;
    unsigned index = (unsigned)x / 2 * 75 + iy / 4;
    pixels[index] &= (uint8_t)~(1u << (7 - ((iy % 4) * 2 + (unsigned)x % 2)));
}
void cabin_board_clear(void) { memset(pixels, 255, sizeof pixels); }
void cabin_board_square(int x, int y, unsigned side) {
    if (side > 400) return;
    for (unsigned dx = 0; dx < side; ++dx)
        for (unsigned dy = 0; dy < side; ++dy)
            pixel(x + (int)dx, y + (int)dy);
}
void cabin_board_text(int x,int y,const char *text,int scale) { cabin_text_draw(x,y,text,scale,pixel); }
void cabin_board_rect(int x,int y,unsigned width,unsigned height) {
    if(width>400 || height>300)return;
    for(unsigned a=0;a<width;a++)for(unsigned b=0;b<height;b++)pixel(x+(int)a,y+(int)b);
}
esp_err_t cabin_board_flush(void) {
    const uint8_t col[] = {0x12, 0x2a}, row[] = {0, 0xc7};
    esp_err_t e = cmd(0x2a, col, 2);
    if (e != ESP_OK)
        return e;
    e = cmd(0x2b, row, 2);
    if (e != ESP_OK)
        return e;
    return cmd(0x2c, pixels, sizeof pixels);
}
bool cabin_board_key_pressed(void) { return gpio_get_level(KEY) == 0; }
int cabin_board_battery_mv(void) {
    int raw, mv;
    if (!calibration || !adc)
        return -1;
    if (adc_oneshot_read(adc, ADC_CHANNEL_3, &raw) != ESP_OK)
        return -1;
    if (adc_cali_raw_to_voltage(calibration, raw, &mv) != ESP_OK)
        return -1;
    return mv * 3;
}
esp_err_t cabin_board_init(void) {
    gpio_config_t outputs = {.pin_bit_mask = (1ULL << DC) | (1ULL << RST) | (1ULL << AMP),
                             .mode = GPIO_MODE_OUTPUT};
    esp_err_t e = gpio_config(&outputs);
    if (e != ESP_OK)
        return e;
    gpio_set_level(AMP, 0);
    gpio_config_t key = {
        .pin_bit_mask = 1ULL << KEY, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    e = gpio_config(&key);
    if (e != ESP_OK)
        return e;
    spi_bus_config_t bus = {.mosi_io_num = MOSI,
                            .miso_io_num = -1,
                            .sclk_io_num = CLK,
                            .quadwp_io_num = -1,
                            .quadhd_io_num = -1,
                            .max_transfer_sz = sizeof pixels};
    e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e != ESP_OK)
        return e;
    spi_device_interface_config_t device = {
        .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = CS, .queue_size = 1};
    e = spi_bus_add_device(SPI2_HOST, &device, &spi);
    if (e != ESP_OK)
        return e;
    gpio_set_level(RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    static const struct {
        uint8_t command, length, data[10];
    } init[] = {{0xd6, 2, {0x17, 0x02}},
                {0xd1, 1, {1}},
                {0xc0, 2, {0x11, 4}},
                {0xc1, 4, {0x69, 0x69, 0x69, 0x69}},
                {0xc2, 4, {0x19, 0x19, 0x19, 0x19}},
                {0xc4, 4, {0x4b, 0x4b, 0x4b, 0x4b}},
                {0xc5, 4, {0x19, 0x19, 0x19, 0x19}},
                {0xd8, 2, {0x80, 0xe9}},
                {0xb2, 1, {2}},
                {0xb3, 10, {0xe5, 0xf6, 5, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45}},
                {0xb4, 8, {5, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45}},
                {0x62, 3, {0x32, 3, 0x1f}},
                {0xb7, 1, {0x13}},
                {0xb0, 1, {0x64}},
                {0x11, 0, {0}},
                {0xc9, 1, {0}},
                {0x36, 1, {0x48}},
                {0x3a, 1, {0x11}},
                {0xb9, 1, {0x20}},
                {0xb8, 1, {0x29}},
                {0x21, 0, {0}},
                {0x2a, 2, {0x12, 0x2a}},
                {0x2b, 2, {0, 0xc7}},
                {0x35, 1, {0}},
                {0xd0, 1, {0xff}},
                {0x38, 0, {0}},
                {0x29, 0, {0}}};
    for (size_t i = 0; i < sizeof init / sizeof init[0]; i++) {
        e = cmd(init[i].command, init[i].data, init[i].length);
        if (e != ESP_OK)
            return e;
        if (init[i].command == 0x11)
            vTaskDelay(pdMS_TO_TICKS(200));
    }
    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&unit, &adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t channel = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
        if (adc_oneshot_config_channel(adc, ADC_CHANNEL_3, &channel) == ESP_OK) {
            adc_cali_curve_fitting_config_t cal = {.unit_id = ADC_UNIT_1,
                                                   .chan = ADC_CHANNEL_3,
                                                   .atten = ADC_ATTEN_DB_12,
                                                   .bitwidth = ADC_BITWIDTH_12};
            if (adc_cali_create_scheme_curve_fitting(&cal, &calibration) != ESP_OK)
                calibration = NULL;
        }
    }
    cabin_board_clear();
    return ESP_OK;
}
