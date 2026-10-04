#include "config.h"
#include "cabin_text.h"
#include "json_guard.h"
#include "nvs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool ascii_alnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}
static bool string_field(const cJSON *j, const char *key, char *dest, size_t cap, bool empty) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    if (!cJSON_IsString(v) || strlen(v->valuestring) >= cap || (!empty && !v->valuestring[0]))
        return false;
    strcpy(dest, v->valuestring);
    return true;
}
static bool identifier(const char *s, unsigned minimum, unsigned maximum, bool hex) {
    size_t n = strlen(s);
    if (n < minimum || n > maximum)
        return false;
    for (size_t i = 0; i < n; i++)
        if (hex ? !((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))
                : !(ascii_alnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_'))
            return false;
    return true;
}
static bool unique_keys(const cJSON *j) {
    if (!cJSON_IsObject(j))
        return false;
    for (const cJSON *a = j->child; a; a = a->next)
        for (const cJSON *b = a->next; b; b = b->next)
            if (!a->string || !b->string || !strcmp(a->string, b->string))
                return false;
    return true;
}
static bool integer(const cJSON *j, const char *key, unsigned low, unsigned high, unsigned *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < low ||
        v->valuedouble > high || v->valuedouble != floor(v->valuedouble))
        return false;
    *out = (unsigned)v->valuedouble;
    return true;
}
bool cabin_config_endpoint(const char *input, char output[257]) {
    if (!input || !output || strncmp(input, "https://", 8) || strlen(input) > 240)
        return false;
    const char *host = input + 8, *slash = strchr(host, '/');
    size_t hostlen = slash ? (size_t)(slash - host) : strlen(host);
    if (!hostlen || strchr(host, '@') || strchr(host, '?') || strchr(host, '#') || strchr(host, '\\'))
        return false;
    size_t hostname = hostlen;
    for (size_t i = 0; i < hostlen; ++i) {
        if (host[i] == ':') {
            if (hostname != hostlen || !i || i + 1 == hostlen)
                return false;
            hostname = i;
            unsigned port = 0;
            for (size_t p = i + 1; p < hostlen; ++p) {
                if (host[p] < '0' || host[p] > '9' || port > 6553)
                    return false;
                port = port * 10 + (unsigned)(host[p] - '0');
            }
            if (!port || port > 65535)
                return false;
            break;
        }
        if (!(ascii_alnum((unsigned char)host[i]) || host[i] == '.' || host[i] == '-'))
            return false;
    }
    if (!hostname || !ascii_alnum((unsigned char)host[0]) ||
        !ascii_alnum((unsigned char)host[hostname - 1]))
        return false;
    if (slash && strcmp(slash, "/") && strcmp(slash, "/v1/ingest"))
        return false;
    int n = snprintf(output, 257, "https://%.*s/v1/ingest", (int)hostlen, host);
    return n > 0 && n < 257;
}
static bool sensor_id(const char *s) {
    if (strlen(s) != 12)
        return false;
    for (unsigned k = 0; k < 12; k++)
        if (!((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'A' && s[k] <= 'F')))
            return false;
    return true;
}
static bool threshold(const cJSON *j, const char *key, double *out, double low, double high) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    *out = NAN;
    if (!v || cJSON_IsNull(v))
        return true;
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < low || v->valuedouble > high)
        return false;
    *out = v->valuedouble;
    return true;
}
static bool read_sensors(const cJSON *a, cabin_config_t *c, bool server) {
    int n = cJSON_GetArraySize(a);
    if (!cJSON_IsArray(a) || n < 0 || n > CABIN_MAX_SENSORS)
        return false;
    memset(c->sensors, 0, sizeof c->sensors);
    for (int i = 0; i < n; i++) {
        const cJSON *j = cJSON_GetArrayItem(a, i);
        cabin_sensor_config_t *s = &c->sensors[i];
        if (!unique_keys(j) || !string_field(j, server ? "sensor_id" : "id", s->id, sizeof s->id, false) ||
            !sensor_id(s->id) || !string_field(j, "name", s->name, sizeof s->name, false) || !cabin_name_valid(s->name))
            return false;
        s->display_order = (unsigned)i;
        if ((server || cJSON_HasObjectItem(j, "display_order")) &&
            !integer(j, "display_order", 0, 99, &s->display_order))
            return false;
        if (!threshold(j, "low_temperature_c", &s->low_temperature_c, -80, 100) ||
            !threshold(j, "high_temperature_c", &s->high_temperature_c, -80, 100) ||
            !threshold(j, "high_humidity_pct", &s->high_humidity_pct, 0, 100))
            return false;
        if (isfinite(s->low_temperature_c) && isfinite(s->high_temperature_c) &&
            s->low_temperature_c >= s->high_temperature_c)
            return false;
        for (int k = 0; k < i; k++)
            if (!strcmp(c->sensors[k].id, s->id))
                return false;
    }
    c->sensor_count = (unsigned)n;
    return true;
}
bool cabin_config_enrolled(const cabin_config_t *c) {
    return c && !c->local_only && c->gateway_id[0] && c->token[0] && !c->enrollment_token[0];
}
bool cabin_config_parse(const char *text, cabin_config_t *c) {
    if (!text || !c || strlen(text) > 3500)
        return false;
    cJSON *j = cabin_json_parse(text, 3500);
    if (!unique_keys(j)) {
        cJSON_Delete(j);
        return false;
    }
    cabin_config_t next = {0};
    next.interval_seconds = 300;
    char endpoint[257];
    const cJSON *local = cJSON_GetObjectItemCaseSensitive(j, "local_only");
    bool valid = !local || cJSON_IsBool(local);
    next.local_only = cJSON_IsTrue(local);
    valid = valid && string_field(j, "ssid", next.ssid, sizeof next.ssid, next.local_only) &&
                 string_field(j, "password", next.password, sizeof next.password, true) &&
                 string_field(j, "endpoint", endpoint, sizeof endpoint, next.local_only) &&
                 string_field(j, "token", next.token, sizeof next.token, next.local_only);
    if (valid && next.local_only)
        valid = !endpoint[0] && !next.token[0] && (next.ssid[0] || !next.password[0]);
    else if (valid)
        valid = cabin_config_endpoint(endpoint, next.endpoint) && identifier(next.token, 43, 128, false);
    if (cJSON_HasObjectItem(j, "interval_seconds"))
        valid = valid && integer(j, "interval_seconds", 60, 300, &next.interval_seconds) &&
                (next.interval_seconds == 60 || next.interval_seconds == 300);
    if (cJSON_HasObjectItem(j, "config_version"))
        valid = valid && integer(j, "config_version", 0, 2147483647, &next.config_version);
    if (cJSON_HasObjectItem(j, "enrollment_token"))
        valid = valid && string_field(j, "enrollment_token", next.enrollment_token, sizeof next.enrollment_token, true);
    if (cJSON_HasObjectItem(j, "redemption_id"))
        valid = valid && string_field(j, "redemption_id", next.redemption_id, sizeof next.redemption_id, true);
    if (cJSON_HasObjectItem(j, "gateway_id"))
        valid = valid && string_field(j, "gateway_id", next.gateway_id, sizeof next.gateway_id, true);
    if (cJSON_HasObjectItem(j, "site_id"))
        valid = valid && string_field(j, "site_id", next.site_id, sizeof next.site_id, true) &&
                (!next.site_id[0] || identifier(next.site_id, 1, 64, false));
    if (next.local_only)
        valid = valid && !next.gateway_id[0] && !next.site_id[0] && !next.enrollment_token[0] &&
                !next.redemption_id[0] && next.config_version == 0;
    else if (next.enrollment_token[0])
        valid = valid && identifier(next.enrollment_token, 43, 43, false) &&
                identifier(next.redemption_id, 32, 32, true) &&
                (!next.gateway_id[0] || identifier(next.gateway_id, 1, 64, false));
    else
        valid = valid && identifier(next.gateway_id, 1, 64, false);
    valid = valid && read_sensors(cJSON_GetObjectItemCaseSensitive(j, "sensors"), &next, false);
    if (valid)
        *c = next;
    memset(&next, 0, sizeof next);
    cJSON_Delete(j);
    return valid;
}
esp_err_t cabin_config_load(cabin_config_t *c) {
    if (!c)
        return ESP_ERR_INVALID_ARG;
    nvs_handle_t n;
    esp_err_t e = nvs_open("cabin", NVS_READONLY, &n);
    if (e != ESP_OK)
        return e;
    /* Parsing a saved configuration already needs its candidate structure and
     * cJSON call frames. Keep this 3.5 KiB input off the 6 KiB startup stack. */
    const size_t capacity = 3501;
    char *text = calloc(capacity, 1);
    if (!text) {
        nvs_close(n);
        return ESP_ERR_NO_MEM;
    }
    size_t len = capacity;
    e = nvs_get_str(n, "json", text, &len);
    nvs_close(n);
    if (e != ESP_OK) {
        memset(text, 0, capacity);
        free(text);
        return e;
    }
    bool valid = len > 0 && len <= capacity && text[len - 1] == 0 && cabin_config_parse(text, c);
    memset(text, 0, capacity);
    free(text);
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}
static bool terminated(const char *value, size_t capacity) { return memchr(value, 0, capacity) != NULL; }
static void number(cJSON *j, const char *key, double value) {
    if (isfinite(value))
        cJSON_AddNumberToObject(j, key, value);
    else
        cJSON_AddNullToObject(j, key);
}
static bool same_remote_config(const cabin_config_t *a, const cabin_config_t *b);
static bool same_stored_config(const cabin_config_t *a, const cabin_config_t *b) {
    return !strcmp(a->ssid, b->ssid) && !strcmp(a->password, b->password) &&
           !strcmp(a->endpoint, b->endpoint) && !strcmp(a->token, b->token) &&
           !strcmp(a->gateway_id, b->gateway_id) && !strcmp(a->site_id, b->site_id) &&
           !strcmp(a->enrollment_token, b->enrollment_token) &&
           !strcmp(a->redemption_id, b->redemption_id) && a->config_version == b->config_version &&
           a->local_only == b->local_only &&
           same_remote_config(a, b);
}
esp_err_t cabin_config_save(const cabin_config_t *c) {
    if (!c || c->sensor_count > CABIN_MAX_SENSORS ||
        !terminated(c->ssid, sizeof c->ssid) || !terminated(c->password, sizeof c->password) ||
        !terminated(c->endpoint, sizeof c->endpoint) || !terminated(c->token, sizeof c->token) ||
        !terminated(c->gateway_id, sizeof c->gateway_id) || !terminated(c->site_id, sizeof c->site_id) ||
        !terminated(c->enrollment_token, sizeof c->enrollment_token) ||
        !terminated(c->redemption_id, sizeof c->redemption_id))
        return ESP_ERR_INVALID_ARG;
    for (unsigned i = 0; i < c->sensor_count; ++i)
        if (!terminated(c->sensors[i].id, sizeof c->sensors[i].id) ||
            !terminated(c->sensors[i].name, sizeof c->sensors[i].name))
            return ESP_ERR_INVALID_ARG;
    cJSON *j = cJSON_CreateObject(), *a = cJSON_CreateArray();
    if (!j || !a) {
        cJSON_Delete(j);
        cJSON_Delete(a);
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(j, "ssid", c->ssid);
    cJSON_AddStringToObject(j, "password", c->password);
    cJSON_AddStringToObject(j, "endpoint", c->endpoint);
    cJSON_AddStringToObject(j, "token", c->token);
    cJSON_AddStringToObject(j, "gateway_id", c->gateway_id);
    cJSON_AddStringToObject(j, "site_id", c->site_id);
    cJSON_AddStringToObject(j, "enrollment_token", c->enrollment_token);
    cJSON_AddStringToObject(j, "redemption_id", c->redemption_id);
    cJSON_AddNumberToObject(j, "interval_seconds", c->interval_seconds);
    cJSON_AddNumberToObject(j, "config_version", c->config_version);
    cJSON_AddBoolToObject(j, "local_only", c->local_only);
    cJSON_AddItemToObject(j, "sensors", a);
    for (unsigned i = 0; i < c->sensor_count; i++) {
        cJSON *s = cJSON_CreateObject();
        if (!s) {
            cJSON_Delete(j);
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(s, "id", c->sensors[i].id);
        cJSON_AddStringToObject(s, "name", c->sensors[i].name);
        cJSON_AddNumberToObject(s, "display_order", c->sensors[i].display_order);
        number(s, "low_temperature_c", c->sensors[i].low_temperature_c);
        number(s, "high_temperature_c", c->sensors[i].high_temperature_c);
        number(s, "high_humidity_pct", c->sensors[i].high_humidity_pct);
        cJSON_AddItemToArray(a, s);
    }
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!text)
        return ESP_ERR_NO_MEM;
    cabin_config_t check;
    esp_err_t e = ESP_ERR_INVALID_ARG;
    if (strlen(text) <= 3500 && cabin_config_parse(text, &check) && same_stored_config(c, &check)) {
        nvs_handle_t n;
        e = nvs_open("cabin", NVS_READWRITE, &n);
        if (e == ESP_OK) {
            e = nvs_set_str(n, "json", text);
            if (e == ESP_OK)
                e = nvs_commit(n);
            nvs_close(n);
        }
    }
    memset(text, 0, strlen(text));
    cJSON_free(text);
    memset(&check, 0, sizeof check);
    return e;
}
static bool equal_value(double a, double b) { return (isnan(a) && isnan(b)) || a == b; }
static bool same_remote_config(const cabin_config_t *a, const cabin_config_t *b) {
    if (a->interval_seconds != b->interval_seconds || a->sensor_count != b->sensor_count)
        return false;
    for (unsigned i = 0; i < a->sensor_count; ++i) {
        const cabin_sensor_config_t *x = &a->sensors[i], *y = &b->sensors[i];
        if (strcmp(x->id, y->id) || strcmp(x->name, y->name) || x->display_order != y->display_order ||
            !equal_value(x->low_temperature_c, y->low_temperature_c) ||
            !equal_value(x->high_temperature_c, y->high_temperature_c) ||
            !equal_value(x->high_humidity_pct, y->high_humidity_pct))
            return false;
    }
    return true;
}
bool cabin_config_accept(cabin_config_t *c, const cJSON *j) {
    if (!c || c->local_only || !unique_keys(j))
        return false;
    unsigned schema, version, measurement, upload, stale;
    if (!integer(j, "schema_version", 1, 1, &schema) ||
        !integer(j, "version", 1, 2147483647, &version) || version < c->config_version ||
        !integer(j, "measurement_interval_seconds", 60, 300, &measurement) ||
        (measurement != 60 && measurement != 300) ||
        !integer(j, "upload_interval_seconds", measurement, measurement, &upload) ||
        !integer(j, "stale_after_seconds", 300, 300, &stale))
        return false;
    cabin_config_t next = *c;
    char gateway[65], site[65];
    if (!string_field(j, "gateway_id", gateway, sizeof gateway, false) || !identifier(gateway, 1, 64, false) ||
        (c->gateway_id[0] && strcmp(gateway, c->gateway_id)) ||
        !string_field(j, "site_id", site, sizeof site, false) || !identifier(site, 1, 64, false) ||
        (c->site_id[0] && strcmp(site, c->site_id)))
        return false;
    strcpy(next.gateway_id, gateway);
    strcpy(next.site_id, site);
    next.config_version = version;
    next.interval_seconds = measurement;
    if (!read_sensors(cJSON_GetObjectItemCaseSensitive(j, "sensors"), &next, true) ||
        (version == c->config_version && version > 0 && !same_remote_config(c, &next))) {
        memset(&next, 0, sizeof next);
        return false;
    }
    memset(next.enrollment_token, 0, sizeof next.enrollment_token);
    *c = next;
    memset(&next, 0, sizeof next);
    return true;
}
