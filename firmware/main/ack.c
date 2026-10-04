#include "ack.h"
#include "cJSON.h"
#include <math.h>
#include <string.h>

/* Check nesting before recursive cJSON parsing, including braces in strings. */
static bool bounded_json(const char *text) {
    bool string = false, escaped = false;
    unsigned depth = 0;
    for (unsigned i = 0; i < 8192; ++i) {
        char c = text[i];
        if (!c) return !string && !depth;
        if (string) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') string = false;
        } else if (c == '"') string = true;
        else if (c == '{' || c == '[') { if (++depth > 8) return false; }
        else if (c == '}' || c == ']') { if (!depth) return false; --depth; }
    }
    return false;
}
static bool fields(const cJSON *object, const char *const *names, unsigned count) {
    if (!cJSON_IsObject(object)) return false;
    unsigned seen = 0;
    for (const cJSON *p = object->child; p; p = p->next) {
        unsigned i;
        for (i = 0; i < count; ++i) if (p->string && !strcmp(p->string, names[i])) break;
        if (i == count || (seen & (1u << i))) return false;
        seen |= 1u << i;
    }
    return seen == (1u << count) - 1;
}
static bool identifier(const cJSON *id, bool nullable) {
    if (nullable && cJSON_IsNull(id)) return true;
    if (!cJSON_IsString(id) || strlen(id->valuestring) != 32) return false;
    for (const char *c = id->valuestring; *c; ++c)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) return false;
    return true;
}
static uint32_t reason(const char *code) {
    static const char *const names[] = {
        "invalid_record", "sensor_not_registered", "record_conflict", "expired_record", "future_record"
    };
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (!strcmp(code, names[i])) return i + 1;
    return 0;
}
bool cabin_ack_parse(const char *json, const cabin_record_t *records,
                     unsigned count, cabin_ack_t *out) {
    if (!out) return false;
    memset(out, 0, sizeof *out);
    if (!json || (count && !records) || count > CABIN_ACK_MAX_RECORDS || !bounded_json(json)) return false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    static const char *const root_fields[] = {"schema_version", "acknowledged", "rejected", "server_time"};
    static const char *const reject_fields[] = {"record_id", "code", "retryable"};
    bool valid = fields(root, root_fields, 4);
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(root, "schema_version"),
                *acks = cJSON_GetObjectItemCaseSensitive(root, "acknowledged"),
                *rejects = cJSON_GetObjectItemCaseSensitive(root, "rejected"),
                *time = cJSON_GetObjectItemCaseSensitive(root, "server_time");
    valid = valid && cJSON_IsNumber(schema) && schema->valuedouble == 1 &&
        cJSON_IsArray(acks) && cJSON_IsArray(rejects) && cJSON_GetArraySize(acks) <= 20 &&
        cJSON_GetArraySize(rejects) <= 20 && cJSON_IsNumber(time) && isfinite(time->valuedouble) &&
        time->valuedouble >= 0 && time->valuedouble <= 9007199254740991.0 && floor(time->valuedouble) == time->valuedouble;
    if (valid && !count && (cJSON_GetArraySize(acks) || cJSON_GetArraySize(rejects))) valid = false;
    const cJSON *item;
    cJSON_ArrayForEach(item, acks) if (!identifier(item, false)) valid = false;
    cJSON_ArrayForEach(item, rejects) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "record_id"),
                    *code = cJSON_GetObjectItemCaseSensitive(item, "code"),
                    *retry = cJSON_GetObjectItemCaseSensitive(item, "retryable");
        if (!fields(item, reject_fields, 3) || !identifier(id, true) || !cJSON_IsString(code) ||
            !code->valuestring[0] || strlen(code->valuestring) > 64 || !cJSON_IsBool(retry)) valid = false;
    }
    if (valid) for (unsigned i = 0; i < count; ++i) {
        bool acknowledged = false, rejected = false, retry = false;
        uint32_t rejected_reason = 0;
        cJSON_ArrayForEach(item, acks)
            if (!strcmp(item->valuestring, records[i].record_id)) acknowledged = true;
        cJSON_ArrayForEach(item, rejects) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "record_id");
            if (!cJSON_IsString(id) || strcmp(id->valuestring, records[i].record_id)) continue;
            const cJSON *code = cJSON_GetObjectItemCaseSensitive(item, "code"),
                        *again = cJSON_GetObjectItemCaseSensitive(item, "retryable");
            uint32_t this_reason = reason(code->valuestring);
            /* Multiple different terminal decisions are not a coherent result. */
            if (rejected && rejected_reason != this_reason) retry = true;
            rejected = true;
            if (cJSON_IsTrue(again) || !this_reason) retry = true;
            if (!strcmp(code->valuestring, "quota_exhausted")) out->quota = true;
            rejected_reason = this_reason;
        }
        if (acknowledged && rejected) retry = true;
        if (!acknowledged && !rejected) retry = true;
        if (retry) out->retry = true;
        else if (acknowledged) out->acknowledged |= (uint16_t)(1u << i);
        else if (rejected_reason) {
            out->quarantined |= (uint16_t)(1u << i);
            out->reasons[i] = rejected_reason;
        }
    }
    cJSON_Delete(root);
    return valid;
}
