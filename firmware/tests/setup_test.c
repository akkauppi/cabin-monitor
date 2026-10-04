#include "setup.h"
#include "cloud_discovery.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Explicitly modeled NVS atomic commit, not flash/power-failure validation. */
static char stored[3501], staged[3501];
static bool opened, writable;
static esp_err_t commit_failure;
static unsigned commits;
esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out) {
    assert(!strcmp(name, "cabin") && !opened);
    if (mode == NVS_READONLY && !stored[0])
        return ESP_ERR_NVS_NOT_FOUND;
    opened = true;
    writable = mode == NVS_READWRITE;
    strcpy(staged, stored);
    *out = 1;
    return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *length) {
    assert(opened && handle == 1 && !strcmp(key, "json"));
    if (*length < strlen(stored) + 1)
        return ESP_ERR_NVS_INVALID_LENGTH;
    strcpy(out, stored);
    *length = strlen(stored) + 1;
    return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
    assert(opened && writable && handle == 1 && !strcmp(key, "json"));
    assert(strlen(value) < sizeof staged);
    strcpy(staged, value);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
    assert(opened && writable && handle == 1);
    if (commit_failure)
        return commit_failure;
    strcpy(stored, staged);
    ++commits;
    return ESP_OK;
}
void nvs_close(nvs_handle_t handle) {
    assert(opened && handle == 1);
    opened = writable = false;
    memset(staged, 0, sizeof staged);
}

static const char csrf[] = "0123456789abcdef0123456789abcdef";
static const char enrollment[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopq";
static char *body(const char *ssid, const char *password, const char *endpoint,
                   const char *credential, const char *session) {
    cJSON *j = cJSON_CreateObject();
    assert(j);
    cJSON_AddStringToObject(j, "ssid", ssid);
    cJSON_AddStringToObject(j, "password", password);
    cJSON_AddStringToObject(j, "endpoint", endpoint);
    cJSON_AddStringToObject(j, "enrollment", credential);
    cJSON_AddStringToObject(j, "csrf", session);
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    assert(text);
    return text;
}
static const char *submit(const cabin_config_t *base, bool valid, cabin_config_t *next,
                           bool *fresh, const char *ssid, const char *password,
                           const char *endpoint, const char *credential, const char *session) {
    char *text = body(ssid, password, endpoint, credential, session);
    const char *result = cabin_setup_form(text, csrf, base, valid, next, fresh);
    cJSON_free(text);
    return result;
}
static const char *submit_mode(const cabin_config_t *base, bool valid, cabin_config_t *next,
                               bool *fresh, const char *mode, const char *ssid, const char *password,
                               const char *endpoint, const char *credential) {
    char *old = body(ssid, password, endpoint, credential, csrf);
    cJSON *j = cJSON_Parse(old);
    cJSON_free(old);
    assert(j);
    cJSON_AddStringToObject(j, "mode", mode);
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    assert(text);
    const char *result = cabin_setup_form(text, csrf, base, valid, next, fresh);
    cJSON_free(text);
    return result;
}
static cJSON *server_configuration(unsigned version, unsigned interval) {
    cJSON *j = cJSON_CreateObject(), *sensors = cJSON_CreateArray();
    assert(j && sensors);
    cJSON_AddNumberToObject(j, "schema_version", 1);
    cJSON_AddNumberToObject(j, "version", version);
    cJSON_AddNumberToObject(j, "measurement_interval_seconds", interval);
    cJSON_AddNumberToObject(j, "upload_interval_seconds", interval);
    cJSON_AddNumberToObject(j, "stale_after_seconds", 300);
    cJSON_AddStringToObject(j, "gateway_id", "gateway-one");
    cJSON_AddStringToObject(j, "site_id", "site-one");
    cJSON_AddItemToObject(j, "sensors", sensors);
    return j;
}
static void config_persistence(void) {
    cabin_config_t empty = {0}, pending, loaded;
    bool fresh;
    assert(cabin_config_load(&loaded) == ESP_ERR_NVS_NOT_FOUND);
    assert(!submit(&empty, false, &pending, &fresh, "Cabin", "network-password",
                   "https://gateway.example/", enrollment, csrf));
    strcpy(pending.token, enrollment); /* Synthetic deterministic device-token fixture. */
    strcpy(pending.redemption_id, csrf);
    assert(cabin_config_save(&pending) == ESP_OK && commits == 1);
    assert(cabin_config_load(&loaded) == ESP_OK);
    assert(!cabin_config_enrolled(&loaded));
    assert(!strcmp(loaded.token, pending.token) && !strcmp(loaded.redemption_id, pending.redemption_id));
    assert(!strcmp(loaded.enrollment_token, pending.enrollment_token));
    assert(loaded.sensor_count == 0 && loaded.interval_seconds == 300);
    /* Lost enrollment response: reloading retains the same redemption and token. */
    assert(cabin_config_load(&loaded) == ESP_OK && !strcmp(loaded.redemption_id, csrf));
    cJSON *server = server_configuration(1, 300);
    assert(cabin_config_accept(&loaded, server));
    assert(cabin_config_enrolled(&loaded) && !loaded.enrollment_token[0]);
    assert(!strcmp(loaded.token, pending.token));
    assert(cabin_config_save(&loaded) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && cabin_config_enrolled(&loaded));
    assert(cabin_config_accept(&loaded, server)); /* Idempotent same response. */
    assert(!strcmp(loaded.site_id, "site-one"));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "site_id", cJSON_CreateString("site-two"));
    assert(!cabin_config_accept(&loaded, server));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "site_id", cJSON_CreateString("site-one"));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "gateway_id", cJSON_CreateString("another-gateway"));
    cabin_config_t before = loaded;
    assert(!cabin_config_accept(&loaded, server));
    assert(!memcmp(&loaded, &before, sizeof loaded));
    cJSON_Delete(server);
    server = server_configuration(2, 60);
    cJSON *sensors = cJSON_GetObjectItemCaseSensitive(server, "sensors");
    for (unsigned i = 0; i < CABIN_MAX_SENSORS; ++i) {
        cJSON *sensor = cJSON_CreateObject();
        char id[13];
        snprintf(id, sizeof id, "AABBCCDDEE%02X", i);
        cJSON_AddStringToObject(sensor, "sensor_id", id);
        cJSON_AddStringToObject(sensor, "name", "Sisällä ÄäÖöÅå");
        cJSON_AddNumberToObject(sensor, "display_order", i);
        cJSON_AddNumberToObject(sensor, "low_temperature_c", -80);
        cJSON_AddNumberToObject(sensor, "high_temperature_c", 100);
        cJSON_AddNumberToObject(sensor, "high_humidity_pct", 95);
        cJSON_AddItemToArray(sensors, sensor);
    }
    assert(cabin_config_accept(&loaded, server));
    assert(loaded.sensor_count == CABIN_MAX_SENSORS && loaded.interval_seconds == 60);
    assert(cabin_config_save(&loaded) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && loaded.sensor_count == CABIN_MAX_SENSORS);
    assert(loaded.sensors[0].low_temperature_c == -80 && loaded.sensors[0].high_temperature_c == 100);
    assert(loaded.sensors[0].high_humidity_pct == 95);
    assert(!strcmp(loaded.sensors[0].name,"Sisällä ÄäÖöÅå"));
    assert(cabin_config_accept(&loaded, server));
    cJSON *first = cJSON_GetArrayItem(sensors, 0);
    cJSON_ReplaceItemInObjectCaseSensitive(first, "display_order", cJSON_CreateNumber(99));
    assert(!cabin_config_accept(&loaded, server)); /* Same version cannot change order. */
    cJSON_ReplaceItemInObjectCaseSensitive(first, "display_order", cJSON_CreateNumber(0));
    cJSON_ReplaceItemInObjectCaseSensitive(first, "low_temperature_c", cJSON_CreateNumber(-79));
    assert(!cabin_config_accept(&loaded, server)); /* Or warnings. */
    cJSON_ReplaceItemInObjectCaseSensitive(first, "low_temperature_c", cJSON_CreateNumber(-80));
    cJSON_ReplaceItemInObjectCaseSensitive(first, "name", cJSON_CreateString("Changed name"));
    assert(!cabin_config_accept(&loaded, server));
    cJSON_ReplaceItemInObjectCaseSensitive(first, "name", cJSON_CreateString("Sisällä ÄäÖöÅå"));
    assert(cabin_config_accept(&loaded, server));
    cJSON_AddItemToArray(sensors, cJSON_Duplicate(cJSON_GetArrayItem(sensors, 0), true));
    before = loaded;
    assert(!cabin_config_accept(&loaded, server));
    assert(!memcmp(&loaded, &before, sizeof loaded));
    cJSON_DeleteItemFromArray(sensors, CABIN_MAX_SENSORS);
    cJSON_ReplaceItemInObjectCaseSensitive(server, "version", cJSON_CreateNumber(1));
    assert(!cabin_config_accept(&loaded, server));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "version", cJSON_CreateNumber(3));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "measurement_interval_seconds", cJSON_CreateNumber(15));
    assert(!cabin_config_accept(&loaded, server));
    cJSON_ReplaceItemInObjectCaseSensitive(server, "measurement_interval_seconds", cJSON_CreateNumber(300));
    assert(!cabin_config_accept(&loaded, server)); /* Profiles must match upload/storage. */
    cJSON_ReplaceItemInObjectCaseSensitive(server, "upload_interval_seconds", cJSON_CreateNumber(300));
    assert(cabin_config_accept(&loaded, server));
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(sensors, 1), "sensor_id",
                                          cJSON_CreateString("AABBCCDDEE00"));
    assert(!cabin_config_accept(&loaded, server)); /* No duplicate registrations. */
    cJSON_Delete(server);
    loaded.sensors[0].low_temperature_c = NAN;
    loaded.sensors[0].high_temperature_c = NAN;
    loaded.sensors[0].high_humidity_pct = NAN;
    assert(cabin_config_save(&loaded) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && isnan(loaded.sensors[0].low_temperature_c));
    before = loaded;
    strcpy(loaded.ssid, "Would fail");
    commit_failure = ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    assert(cabin_config_save(&loaded) == ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    commit_failure = ESP_OK;
    assert(cabin_config_load(&loaded) == ESP_OK && !strcmp(loaded.ssid, before.ssid));
    /* Malformed local cache and impossible counts must not become valid configs. */
    loaded.sensor_count = CABIN_MAX_SENSORS + 1;
    assert(cabin_config_save(&loaded) == ESP_ERR_INVALID_ARG);
    assert(cabin_config_load(&loaded) == ESP_OK);
    cabin_config_t not_terminated = loaded;
    memset(not_terminated.token, 'a', sizeof not_terminated.token);
    assert(cabin_config_save(&not_terminated) == ESP_ERR_INVALID_ARG);
    not_terminated = loaded;
    memset(not_terminated.sensors[0].name, 'a', sizeof not_terminated.sensors[0].name);
    assert(cabin_config_save(&not_terminated) == ESP_ERR_INVALID_ARG);
    char malformed[3510];
    snprintf(malformed, sizeof malformed, "%s junk", stored);
    assert(!cabin_config_parse(malformed, &loaded));
    cJSON *local = cJSON_Parse(stored);
    cJSON_DeleteItemFromObjectCaseSensitive(local, "site_id");
    char *legacy = cJSON_PrintUnformatted(local);
    assert(cabin_config_parse(legacy, &loaded) && !loaded.site_id[0]);
    cJSON_free(legacy);
    cJSON_ReplaceItemInObjectCaseSensitive(local, "interval_seconds", cJSON_CreateNumber(15));
    char *text = cJSON_PrintUnformatted(local);
    assert(!cabin_config_parse(text, &loaded));
    cJSON_free(text);
    cJSON_ReplaceItemInObjectCaseSensitive(local, "interval_seconds", cJSON_CreateNumber(300));
    cJSON_ReplaceItemInObjectCaseSensitive(local, "endpoint", cJSON_CreateString("http://gateway.example"));
    text = cJSON_PrintUnformatted(local);
    assert(!cabin_config_parse(text, &loaded));
    cJSON_free(text);
    cJSON_Delete(local);
}

static void local_only_config(void) {
    cabin_config_t empty = {0}, local, loaded, next;
    bool fresh = true;
    assert(!submit_mode(&empty, false, &local, &fresh, "local", "", "", "", ""));
    assert(local.local_only && !fresh && !local.ssid[0] && !local.token[0] && !local.endpoint[0]);
    assert(local.interval_seconds == 300 && !cabin_config_enrolled(&local));
    assert(cabin_config_save(&local) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && loaded.local_only);
    assert(!loaded.gateway_id[0] && !loaded.site_id[0]);
    local.sensor_count = 4;
    for (unsigned i = 0; i < local.sensor_count; ++i) {
        cabin_sensor_config_t *s = &local.sensors[i];
        snprintf(s->id, sizeof s->id, "AABBCCDDEE%02X", i & 255u);
        snprintf(s->name, sizeof s->name, "Local %u", i + 1);
        s->display_order = i;
        s->low_temperature_c = s->high_temperature_c = s->high_humidity_pct = NAN;
    }
    assert(cabin_config_save(&local) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && loaded.sensor_count == 4);
    assert(!strcmp(local.sensors[3].id, loaded.sensors[3].id));
    assert(isnan(loaded.sensors[0].low_temperature_c));
    /* Unknown mode strings and cloud secrets cannot silently activate uploads. */
    assert(submit_mode(&empty, false, &next, &fresh, "offline", "", "", "", ""));
    assert(submit_mode(&empty, false, &next, &fresh, "local", "", "password", "", ""));
    assert(submit_mode(&empty, false, &next, &fresh, "local", "", "", "https://gateway.example", ""));
    assert(submit_mode(&empty, false, &next, &fresh, "local", "", "", "", enrollment));
    const char *forbidden[] = {"endpoint", "token", "gateway_id", "site_id", "enrollment_token", "redemption_id"};
    for (unsigned i = 0; i < sizeof forbidden / sizeof forbidden[0]; ++i) {
        cJSON *j = cJSON_Parse(stored);
        cJSON_ReplaceItemInObjectCaseSensitive(j, forbidden[i], cJSON_CreateString(
            !strcmp(forbidden[i], "endpoint") ? "https://gateway.example" : enrollment));
        char *text = cJSON_PrintUnformatted(j);
        assert(text && !cabin_config_parse(text, &next));
        cJSON_free(text);
        cJSON_Delete(j);
    }
    cJSON *j = cJSON_Parse(stored);
    cJSON_ReplaceItemInObjectCaseSensitive(j, "config_version", cJSON_CreateNumber(1));
    char *text = cJSON_PrintUnformatted(j);
    assert(!cabin_config_parse(text, &next));
    cJSON_free(text);
    cJSON_ReplaceItemInObjectCaseSensitive(j, "config_version", cJSON_CreateNumber(0));
    cJSON_ReplaceItemInObjectCaseSensitive(j, "local_only", cJSON_CreateString("true"));
    text = cJSON_PrintUnformatted(j);
    assert(!cabin_config_parse(text, &next));
    cJSON_free(text);
    cJSON_ReplaceItemInObjectCaseSensitive(j, "local_only", cJSON_CreateNull());
    text = cJSON_PrintUnformatted(j);
    assert(!cabin_config_parse(text, &next));
    cJSON_free(text);
    cJSON_Delete(j);
    cJSON *server = server_configuration(1, 300);
    assert(!cabin_config_accept(&local, server)); /* No remote authority in local-only mode. */
    /* Repair stays local, keeps the explicit inventory, and may add Wi-Fi. */
    assert(!submit_mode(&local, true, &next, &fresh, "local", "Cabin", "password", "", ""));
    assert(next.local_only && !fresh && next.sensor_count == 4 && !strcmp(next.ssid, "Cabin"));
    assert(cabin_config_save(&next) == ESP_OK);
    assert(!submit(&next, true, &loaded, &fresh, "", "", "", "", csrf));
    assert(loaded.local_only && loaded.sensor_count == 4 && !loaded.ssid[0]);
    /* Cloud migration requires an explicit mode plus owner credentials. Local
     * inventory survives the pending phase, then server authority replaces it. */
    assert(submit_mode(&local, true, &next, &fresh, "cloud", "Cabin", "password", "https://gateway.example", ""));
    assert(submit_mode(&local, true, &next, &fresh, "cloud", "", "", "https://gateway.example", enrollment));
    assert(!submit_mode(&local, true, &next, &fresh, "cloud", "Cabin", "password", "https://gateway.example", enrollment));
    assert(!next.local_only && fresh && next.sensor_count == 4 && !cabin_config_enrolled(&next));
    assert(!strcmp(next.sensors[0].id, local.sensors[0].id));
    strcpy(next.token, enrollment); /* Same deterministic fixture as the cloud tests. */
    strcpy(next.redemption_id, csrf);
    assert(cabin_config_save(&next) == ESP_OK);
    assert(cabin_config_load(&loaded) == ESP_OK && !loaded.local_only && loaded.sensor_count == 4);
    assert(cabin_config_accept(&loaded, server) && cabin_config_enrolled(&loaded));
    assert(loaded.sensor_count == 0); /* Server configuration is the new authority. */
    assert(submit_mode(&loaded, true, &next, &fresh, "local", "", "", "", ""));
    assert(submit_mode(&next, true, &loaded, &fresh, "local", "", "", "", ""));
    cJSON_Delete(server);
}

int main(void) {
    const char *commands[] = {
        "{\"schema_version\":1,\"configuration_version\":2,\"discovery\":null}",
        "{\"schema_version\":1,\"configuration_version\":2,\"discovery\":{\"request_id\":\"0123456789abcdef0123456789abcdef\",\"seconds\":60}}",
        "{\"schema_version\":1,\"configuration_version\":2,\"discovery\":{\"request_id\":\"0123456789abcdef0123456789abcdef\",\"seconds\":61}}",
        "{\"schema_version\":1,\"configuration_version\":2,\"discovery\":{\"request_id\":\"short\",\"seconds\":60}}",
        "{\"schema_version\":1,\"configuration_version\":2}",
        "{\"schema_version\":2,\"configuration_version\":2,\"discovery\":null}",
        "{\"schema_version\":1,\"configuration_version\":2.5,\"discovery\":null}"
    };
    for (unsigned i = 0; i < sizeof commands / sizeof commands[0]; ++i) {
        cJSON *j = cJSON_Parse(commands[i]);
        cabin_cloud_discovery_command_t command = {0};
        assert(cabin_cloud_discovery_command(j, &command) == (i < 2));
        if (i == 0) assert(command.configuration_version == 2 && !command.request_id[0]);
        if (i == 1) assert(command.seconds == 60 && strlen(command.request_id) == 32);
        cJSON_Delete(j);
    }
    cabin_config_t empty = {0}, next;
    bool fresh = false;
    assert(!submit(&empty, false, &next, &fresh, "Cabin Wi-Fi", "network-password",
                   "https://gateway.example/", enrollment, csrf));
    assert(fresh && next.interval_seconds == 300 && next.sensor_count == 0);
    assert(!strcmp(next.endpoint, "https://gateway.example/v1/ingest"));
    assert(!strcmp(next.enrollment_token, enrollment) && !next.token[0] && !next.redemption_id[0]);
    assert(submit(&empty, false, &next, &fresh, "Cabin", "network-password",
                  "http://gateway.example", enrollment, csrf));
    assert(submit(&empty, false, &next, &fresh, "Cabin", "network-password",
                  "https://user:password@gateway.example", enrollment, csrf));
    assert(submit(&empty, false, &next, &fresh, "Cabin", "network-password",
                  "https://gateway.example", enrollment, "fedcba9876543210fedcba9876543210"));
    assert(submit(&empty, false, &next, &fresh, "Cabin", "network-password",
                  "https://gateway.example", "", csrf));
    assert(submit(&empty, false, &next, &fresh, "Cabin", "network-password",
                  "https://gateway.example", "too-short", csrf));
    assert(submit(&empty, false, &next, &fresh, "", "network-password",
                  "https://gateway.example", enrollment, csrf));
    assert(submit(&empty, false, &next, &fresh, "Cabin\nWi-Fi", "network-password",
                  "https://gateway.example", enrollment, csrf));
    assert(submit(&empty, false, &next, &fresh, "12345678901234567890123456789012345", "network-password",
                  "https://gateway.example", enrollment, csrf));
    assert(submit(&empty, false, &next, &fresh, "Cabin", "short",
                  "https://gateway.example", enrollment, csrf));
    assert(!submit(&empty, false, &next, &fresh, "Cabin", "",
                   "https://gateway.example", enrollment, csrf));
    cabin_config_t existing = next;
    strcpy(existing.gateway_id, "gateway-one");
    strcpy(existing.token, enrollment);
    existing.enrollment_token[0] = 0;
    existing.config_version = 7;
    existing.sensor_count = 1;
    strcpy(existing.sensors[0].id, "AABBCCDDEEFF");
    strcpy(existing.sensors[0].name, "Living room");
    assert(!submit(&existing, true, &next, &fresh, "Replacement network", "replacement-password",
                   "", "", csrf));
    assert(!fresh && !strcmp(next.gateway_id, existing.gateway_id));
    assert(!strcmp(next.token, existing.token) && !strcmp(next.endpoint, existing.endpoint));
    assert(next.sensor_count == 1 && next.config_version == 7);
    assert(!strcmp(next.sensors[0].id, existing.sensors[0].id));
    assert(!strcmp(next.ssid, "Replacement network"));
    assert(!submit(&existing, true, &next, &fresh, "Replacement network", "replacement-password",
                   "https://gateway.example/", "", csrf));
    assert(submit(&existing, true, &next, &fresh, "Replacement network", "replacement-password",
                  "https://different.example/", "", csrf));
    assert(submit(&existing, true, &next, &fresh, "Replacement network", "replacement-password",
                  "https://gateway.example/", enrollment, csrf));
    cabin_config_t pending = existing;
    pending.gateway_id[0] = 0;
    strcpy(pending.enrollment_token, enrollment);
    strcpy(pending.redemption_id, csrf);
    pending.sensor_count = 0;
    assert(!submit(&pending, true, &next, &fresh, "Replacement network", "replacement-password",
                   "", "", csrf));
    assert(!fresh && !strcmp(next.token, pending.token) && !strcmp(next.redemption_id, pending.redemption_id));
    assert(!strcmp(next.enrollment_token, pending.enrollment_token));
    assert(!submit(&pending, true, &next, &fresh, "Replacement network", "replacement-password",
                   "", enrollment, csrf));
    assert(!fresh && !strcmp(next.token, pending.token) && !strcmp(next.redemption_id, pending.redemption_id));
    char replacement[44];
    strcpy(replacement, enrollment);
    replacement[0] = 'Z';
    assert(!submit(&pending, true, &next, &fresh, "Replacement network", "replacement-password",
                   "", replacement, csrf));
    assert(fresh && !next.token[0] && !next.redemption_id[0] && next.config_version == 0);
    char *good = body("Cabin", "password", "https://gateway.example", enrollment, csrf);
    size_t length = strlen(good);
    char repeated[1000];
    snprintf(repeated, sizeof repeated, "%.*s,\"ssid\":\"second\"}", (int)(length - 1), good);
    memset(&next, 0x5a, sizeof next);
    cabin_config_t unchanged = next;
    assert(cabin_setup_form(repeated, csrf, &empty, false, &next, &fresh));
    assert(memcmp(&next, &unchanged, sizeof next) == 0);
    snprintf(repeated, sizeof repeated, "%.*s,\"unexpected\":true}", (int)(length - 1), good);
    assert(cabin_setup_form(repeated, csrf, &empty, false, &next, &fresh));
    snprintf(repeated, sizeof repeated, "%s trailing", good);
    assert(cabin_setup_form(repeated, csrf, &empty, false, &next, &fresh));
    cJSON_free(good);
    char large[CABIN_SETUP_MAX_BODY + 2];
    memset(large, ' ', sizeof large - 1);
    large[sizeof large - 1] = 0;
    assert(cabin_setup_form(large, csrf, &empty, false, &next, &fresh));
    assert(cabin_setup_form("[]", csrf, &empty, false, &next, &fresh));
    char deep[600];
    memset(deep, '[', 299);
    memset(deep + 299, ']', 299);
    deep[598] = 0;
    assert(cabin_setup_form(deep, csrf, &empty, false, &next, &fresh));
    assert(!cabin_config_parse(deep, &next));
    /* The physically connected USB path shares validation and identity
     * protections, while HTTP still fails closed without its session token. */
    const char *usb = "{\"mode\":\"cloud\",\"ssid\":\"USB network\",\"password\":\"\","
        "\"endpoint\":\"https://gateway.example\","
        "\"enrollment\":\"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopq\"}";
    assert(!cabin_setup_usb_form(usb, &empty, false, &next, &fresh));
    assert(fresh && !strcmp(next.ssid, "USB network") && !next.password[0]);
    assert(cabin_setup_form(usb, csrf, &empty, false, &next, &fresh));
    assert(cabin_setup_form(usb, NULL, &empty, false, &next, &fresh));
    const char *repair = "{\"mode\":\"cloud\",\"ssid\":\"USB repair\",\"password\":\"\","
        "\"endpoint\":\"\",\"enrollment\":\"\"}";
    assert(!cabin_setup_usb_form(repair, &existing, true, &next, &fresh));
    assert(!fresh && !strcmp(next.token, existing.token));
    assert(!strcmp(next.gateway_id, existing.gateway_id));
    assert(!strcmp(next.endpoint, existing.endpoint) && next.sensor_count == 1);
    assert(cabin_setup_usb_form(usb, &existing, true, &next, &fresh));
    assert(!cabin_setup_usb_form(usb, &pending, true, &next, &fresh));
    assert(!fresh && !strcmp(next.redemption_id, pending.redemption_id));
    assert(cabin_setup_usb_form(repeated, &empty, false, &next, &fresh));
    assert(cabin_setup_usb_form(large, &empty, false, &next, &fresh));
    assert(cabin_setup_usb_form(deep, &empty, false, &next, &fresh));
    config_persistence();
    local_only_config();
    puts("PASS HTTP/USB setup form/config persistence: bounded input, HTTP CSRF, HTTPS, credential format, immutable endpoint/gateway, Wi-Fi repair, pending-redemption preservation, local-only storage and explicit cloud migration");
    return 0;
}
