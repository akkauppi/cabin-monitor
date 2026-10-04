#pragma once
#include "cJSON.h"
#include <stdbool.h>
typedef struct {
    unsigned configuration_version, seconds;
    char request_id[33];
} cabin_cloud_discovery_command_t;
/* A missing/malformed command is never treated as permission to scan. */
bool cabin_cloud_discovery_command(const cJSON *json, cabin_cloud_discovery_command_t *out);
