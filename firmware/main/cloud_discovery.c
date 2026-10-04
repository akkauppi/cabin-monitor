#include "cloud_discovery.h"
#include <math.h>
#include <string.h>
static bool integer(const cJSON *value, unsigned low, unsigned high) {
    return cJSON_IsNumber(value) && isfinite(value->valuedouble) &&
        value->valuedouble >= low && value->valuedouble <= high &&
        floor(value->valuedouble) == value->valuedouble;
}
bool cabin_cloud_discovery_command(const cJSON *json, cabin_cloud_discovery_command_t *out) {
    if (!out || !cJSON_IsObject(json)) return false;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(json, "schema_version");
    const cJSON *version = cJSON_GetObjectItemCaseSensitive(json, "configuration_version");
    const cJSON *discovery = cJSON_GetObjectItemCaseSensitive(json, "discovery");
    if (!integer(schema, 1, 1) || !integer(version, 1, 2147483647u)) return false;
    cabin_cloud_discovery_command_t next = {.configuration_version = (unsigned)version->valuedouble};
    if (!cJSON_IsNull(discovery)) {
        if (!cJSON_IsObject(discovery)) return false;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(discovery, "request_id");
        const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(discovery, "seconds");
        if (!cJSON_IsString(id) || strlen(id->valuestring) != 32 || !integer(seconds, 1, 60)) return false;
        for (unsigned i = 0; i < 32; ++i)
            if (!((id->valuestring[i] >= '0' && id->valuestring[i] <= '9') ||
                  (id->valuestring[i] >= 'a' && id->valuestring[i] <= 'f'))) return false;
        memcpy(next.request_id, id->valuestring, 33);
        next.seconds = (unsigned)seconds->valuedouble;
    }
    *out = next;
    return true;
}
