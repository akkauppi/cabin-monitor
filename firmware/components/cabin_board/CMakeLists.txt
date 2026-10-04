idf_component_register(SRCS "board.c" "rtc.c" "text.c" INCLUDE_DIRS "include" REQUIRES cabin_time esp_driver_i2c esp_driver_gpio esp_driver_spi esp_adc esp_timer)
