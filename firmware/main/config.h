#pragma once
#include "cabin_core.h"
#include "esp_err.h"
#include "cJSON.h"
typedef struct {
    char id[13], name[49];
    unsigned display_order;
    double low_temperature_c, high_temperature_c, high_humidity_pct;
} cabin_sensor_config_t;
typedef struct {
    char ssid[33], password[65], endpoint[257], token[129], gateway_id[65], site_id[65];
    char enrollment_token[65], redemption_id[33];
    cabin_sensor_config_t sensors[CABIN_MAX_SENSORS];
    unsigned sensor_count, interval_seconds, config_version;
    /* Explicit display/receiver-only operation, without cloud credentials.
     * No upload history is created in this mode. */
    bool local_only;
} cabin_config_t;
esp_err_t cabin_config_load(cabin_config_t *config);
esp_err_t cabin_config_save(const cabin_config_t *config);
bool cabin_config_parse(const char *json,cabin_config_t *config);
/* Validate complete server configuration into a copy before committing/applying. */
bool cabin_config_accept(cabin_config_t *config,const cJSON *configuration);
bool cabin_config_enrolled(const cabin_config_t *config);
bool cabin_config_endpoint(const char *input,char output[257]);
