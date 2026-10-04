#include "cabin_core.h"
#include "cabin_discovery.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "cabin_board.h"
#include "cabin_rtc.h"
#include "cabin_time.h"
#include "config.h"
#include "views.h"
#include "cabin_text.h"
#include "wire.h"
#include "storage.h"
#include "setup.h"
#include "cabin_setup_qr.h"
#include "ack.h"
#include "json_guard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "upload_schedule.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>
#include "cloud_discovery.h"
#include "ota.h"
#include "version.h"

#define RECORD_QUEUE_CAPACITY 20
_Static_assert(CABIN_ACK_MAX_RECORDS == CABIN_STORAGE_BATCH_MAX, "Acknowledgement batch bound");
static const char *TAG = "cabin";
static cabin_config_t config, next_config;
static bool configuration_pending;
static _Atomic bool has_config;
static cabin_discovery_t discovery;
static char boot_id[33];
static QueueHandle_t packets, records;
static SemaphoreHandle_t state_lock;
static TaskHandle_t acquisition_task_handle, display_task_handle;
static TaskHandle_t upload_task_handle, maintenance_task_handle;
static cabin_sensor_t sensors[CABIN_MAX_SENSORS];
typedef struct { uint32_t packets, measurements; int8_t rssi, minimum, maximum; } reception_t;
static reception_t reception[CABIN_MAX_SENSORS];
static cabin_clock_t clock_state;
static _Atomic bool wifi_up, rtc_write_pending, rtc_failed;
static _Atomic bool ble_ready;
static _Atomic bool display_ready, upload_acknowledged;
static _Atomic unsigned acquisition_progress_s;
static _Atomic unsigned wifi_test_until_s;
static _Atomic unsigned setup_joins, setup_disconnect_reason, setup_ip_leases;
static _Atomic unsigned packets_lost, flush_requested, flush_completed;
/* 0 waiting, 1 reachable, 2 transient, 3 auth, 4 throttled, 5 rejected,
 * 6 clock, 7 quota, 8 configuration/NVS, 9 enrollment */
static _Atomic unsigned backend_status, backend_contact_s;
static uint64_t millis(void) { return (uint64_t)esp_timer_get_time() / 1000; }
static void random_id(char id[33]) {
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof bytes);
    for (unsigned i = 0; i < 16; i++)
        snprintf(id + 2 * i, 3, "%02x", bytes[i]);
}
static cabin_config_t configuration(void) {
    cabin_config_t copy;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    copy = config;
    xSemaphoreGive(state_lock);
    return copy;
}
static cabin_clock_t clock_snapshot(void) {
    cabin_clock_t copy;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    copy = clock_state;
    xSemaphoreGive(state_lock);
    return copy;
}
static int sensor_index(const cabin_config_t *c, const char *id) {
    for (unsigned i = 0; i < c->sensor_count; i++)
        if (strcmp(id, c->sensors[i].id) == 0)
            return (int)i;
    return -1;
}
typedef struct { cabin_reading_t reading; uint64_t received_ms; } packet_t;
static int gap_event(struct ble_gap_event *event, void *arg);
static void start_scan(void) {
    if (!atomic_load(&ble_ready) || cabin_setup_radio_busy() || ble_gap_disc_active()) return;
    uint8_t own;
    int rc = ble_hs_util_ensure_addr(0);
    if (rc) { ESP_LOGE(TAG, "BLE identity initialization failed %d", rc); return; }
    if (ble_hs_id_infer_auto(0, &own)) return;
    struct ble_gap_disc_params p = {
        .passive = 1, .itvl = 160, .window = 160, .filter_duplicates = 0};
    rc = ble_gap_disc(own, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc) ESP_LOGW(TAG, "BLE scan start error %d", rc);
}
static int gap_event(struct ble_gap_event *e, void *arg) {
    (void)arg;
    if (e->type == BLE_GAP_EVENT_DISC) {
        packet_t p = {.received_ms = millis()};
        if (cabin_decode_ad(e->disc.data, e->disc.length_data, e->disc.rssi, &p.reading)) {
            /* A callback never waits on a mutex or performs flash/network/display I/O. */
            if (xSemaphoreTake(state_lock, 0) != pdTRUE) {
                atomic_fetch_add(&packets_lost, 1);
                return 0;
            }
            bool registered = sensor_index(&config, p.reading.sensor_id) >= 0;
            bool discovering = discovery.until_ms && p.received_ms < discovery.until_ms;
            xSemaphoreGive(state_lock);
            if ((registered || discovering) && xQueueSend(packets, &p, 0) != pdTRUE)
                atomic_fetch_add(&packets_lost, 1);
        }
    } else if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) start_scan();
    return 0;
}
static void nimble_host(void *arg) {
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}
static void ble_synced(void) {
    atomic_store(&ble_ready, true);
    start_scan();
}
static void sync_clock(struct timeval *tv) {
    if (!cabin_time_sane_utc(tv->tv_sec)) return;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    /* Ordinary SNTP provides no measured uncertainty bound. Do not reconstruct
     * pre-anchor observations by inventing one. */
    bool accepted = cabin_time_set_anchor(&clock_state, millis(),
        (int64_t)tv->tv_sec * 1000 + tv->tv_usec / 1000,
        CABIN_CLOCK_SYNCHRONIZED, UINT32_MAX);
    xSemaphoreGive(state_lock);
    if (accepted) atomic_store(&rtc_write_pending, true);
}
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_DISCONNECTED || id == WIFI_EVENT_STA_STOP))
        atomic_store(&wifi_up, false);
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        atomic_store(&wifi_up, true);
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED)
        atomic_fetch_add(&setup_joins, 1);
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED && data)
        atomic_store(&setup_disconnect_reason, ((wifi_event_ap_stadisconnected_t *)data)->reason);
    if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED)
        atomic_fetch_add(&setup_ip_leases, 1);
}
static void observe(cabin_config_t *c, cabin_window_t *windows, const packet_t *p) {
    int i = sensor_index(c, p->reading.sensor_id);
    xSemaphoreTake(state_lock, portMAX_DELAY);
    cabin_discovery_observe(&discovery, &p->reading, p->received_ms);
    if (i >= 0) {
        reception_t *rx = &reception[i];
        if (!rx->packets) rx->minimum = rx->maximum = p->reading.rssi_dbm;
        rx->rssi = p->reading.rssi_dbm;
        if (rx->rssi < rx->minimum) rx->minimum = rx->rssi;
        if (rx->rssi > rx->maximum) rx->maximum = rx->rssi;
        if (rx->packets < UINT32_MAX) rx->packets++;
        if (cabin_observe(&sensors[i], &windows[i], &p->reading, p->received_ms) &&
            rx->measurements < UINT32_MAX) rx->measurements++;
    }
    xSemaphoreGive(state_lock);
}
static void close_windows(const cabin_config_t *c, cabin_window_t *windows,
                          cabin_clock_t *anchor, uint64_t start, uint64_t end,
                          unsigned *losses) {
    cabin_clock_t finish = clock_snapshot();
    cabin_clock_quality_t quality;
    int64_t wall = -1;
    cabin_time_window(anchor, &finish, start, end, &wall, &quality);
    unsigned lost = atomic_load(&packets_lost);
    for (unsigned i = 0; i < c->sensor_count; i++) {
        cabin_record_t record = {.wall_start = wall, .clock_quality = (uint8_t)quality};
        windows[i].end_ms = end;
        if (lost != *losses) windows[i].quality_flags |= CABIN_COVERAGE_LOSS;
        record.window = windows[i];
        strcpy(record.sensor_id, c->sensors[i].id);
        strcpy(record.boot_id, boot_id);
        random_id(record.record_id);
        /* Local-only/pending setup has no cloud identity. Do not create
         * history that could later be attributed to another gateway. */
        if (cabin_config_enrolled(c) && xQueueSend(records, &record, 0) != pdTRUE)
            cabin_storage_note_loss(1);
        cabin_window_reset(&windows[i], end);
    }
    *anchor = finish;
    *losses = lost;
}
static void acquire_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    cabin_config_t c = configuration();
    cabin_window_t windows[CABIN_MAX_SENSORS];
    uint64_t start = millis();
    cabin_clock_t anchor = clock_snapshot();
    unsigned losses = atomic_load(&packets_lost);
    for (unsigned i = 0; i < c.sensor_count; i++) cabin_window_reset(&windows[i], start);
    for (;;) {
        packet_t p;
        bool got = xQueueReceive(packets, &p, pdMS_TO_TICKS(100)) == pdTRUE;
        uint64_t now = millis(), interval = (uint64_t)c.interval_seconds * 1000;
        atomic_store(&acquisition_progress_s,(unsigned)(now/1000));
        if (got && p.received_ms < start) {
            atomic_fetch_add(&packets_lost, 1);
            got = false;
        }
        /* Place queued packets by reception time before closing their window.
         * A temporarily delayed acquisition task must not move old packets into
         * a newer window or close a window ahead of its queued packets. */
        while (got && p.received_ms >= start + interval) {
            close_windows(&c, windows, &anchor, start, start + interval, &losses);
            start += interval;
            esp_task_wdt_reset();
        }
        if (got) observe(&c, windows, &p);
        while (!uxQueueMessagesWaiting(packets) && now - start >= interval) {
            close_windows(&c, windows, &anchor, start, start + interval, &losses);
            start += interval;
            esp_task_wdt_reset();
        }
        unsigned request = atomic_load(&flush_requested);
        xSemaphoreTake(state_lock, portMAX_DELAY);
        bool changed = configuration_pending;
        xSemaphoreGive(state_lock);
        cabin_clock_t current_clock=clock_snapshot();
        bool time_changed=current_clock.generation!=anchor.generation;
        /* Drain already-received packets before an explicitly requested partial
         * window. Normal profile stays 60/300 seconds; recovery/config changes
         * may create shorter windows, never overlapping averages. */
        if ((changed || time_changed || request != atomic_load(&flush_completed)) &&
            !uxQueueMessagesWaiting(packets) && now > start) {
            /* Recovery must not double the one-minute profile's write rate.
             * When a normal window closed <60s ago, that completed window is
             * already the fresh snapshot; keep collecting the new window. */
            /* A clock transition closes the uncertain partial window now.
             * Subsequent measurements immediately start with a trusted anchor;
             * never invent timestamps for the pre-sync measurements. */
            if (changed || time_changed || now - start >= 60000) {
                close_windows(&c, windows, &anchor, start, now, &losses);
                start = now;
            }
            if (changed) {
                xSemaphoreTake(state_lock, portMAX_DELAY);
                cabin_sensor_t reordered[CABIN_MAX_SENSORS] = {0};
                reception_t reordered_rx[CABIN_MAX_SENSORS] = {0};
                for (unsigned i = 0; i < next_config.sensor_count; i++) {
                    int old = sensor_index(&c, next_config.sensors[i].id);
                    if (old >= 0) { reordered[i] = sensors[old]; reordered_rx[i] = reception[old]; }
                }
                memcpy(sensors, reordered, sizeof sensors);
                memcpy(reception, reordered_rx, sizeof reception);
                config = next_config;
                c = config;
                memset(&next_config, 0, sizeof next_config);
                configuration_pending = false;
                atomic_store(&has_config, true);
                xSemaphoreGive(state_lock);
                for (unsigned i = 0; i < c.sensor_count; i++) cabin_window_reset(&windows[i], start);
            }
            atomic_store(&flush_completed, request);
        }
        esp_task_wdt_reset();
    }
}
static bool local_warning(const cabin_sensor_config_t *c, const cabin_reading_t *r) {
    return (isfinite(r->temperature_c) &&
            ((isfinite(c->low_temperature_c) && r->temperature_c < c->low_temperature_c) ||
             (isfinite(c->high_temperature_c) && r->temperature_c > c->high_temperature_c))) ||
           (isfinite(r->humidity_pct) && isfinite(c->high_humidity_pct) &&
            r->humidity_pct > c->high_humidity_pct);
}
static void display_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    uint64_t last = 0, changed = 0, held = 0;
    unsigned page = 0;
    bool key = false, raw = false, opened = false;
    for (;;) {
        uint64_t now = millis();
        bool press = cabin_board_key_pressed(), redraw = false;
        if (press != raw) { raw = press; changed = now; }
        if (now - changed >= 50 && key != raw) {
            key = raw;
            if (key) { held = now; opened = false; }
            else if (!opened) { ++page; redraw = true; }
        }
        if (key && !opened && now - held >= 5000) {
            cabin_config_t copy = configuration();
            cabin_setup_open(&copy, has_config);
            memset(&copy, 0, sizeof copy);
            opened = true;
            redraw = true;
        }
        if (redraw || now - last >= 10000 || !last) {
            last = now;
            cabin_board_clear();
            char line[80];
            cabin_setup_status_t setup;
            cabin_setup_status(&setup);
            cabin_config_t c = configuration();
            page %= c.sensor_count + 3;
            bool health = page == c.sensor_count + 2;
            cabin_storage_health_t storage = cabin_storage_health();
            cabin_clock_t clock = clock_snapshot();
            if (setup.active) {
                cabin_board_text(8, 8, "1 LIITY VERKKOON", 2);
                cabin_board_text(8, 50, "VERKKO", 1);
                cabin_board_text(8, 69, setup.ssid, 2);
                cabin_board_text(8, 110, "TAI KÄYTÄ SALASANAA", 1);
                cabin_board_text(8, 129, setup.password, 3);
                cabin_board_text(8, 177, "EI INTERNETIÄ TÄSSÄ VERKOSSA", 1);
                cabin_board_text(8, 195, "ANTURIHAKU TAUOLLA", 1);
                cabin_setup_qr_t qr;
                if (cabin_setup_qr_make(setup.ssid, setup.password, &qr)) {
                    /* Five-pixel modules and a four-module white quiet zone:
                     * 185 x 185 pixels, safely inside the 400 x 300 panel. */
                    unsigned side = cabin_setup_qr_side(&qr);
                    for (unsigned y = 0; y < side; ++y)
                        for (unsigned x = 0; x < side; ++x)
                            if (cabin_setup_qr_dark(&qr, x, y))
                                cabin_board_square(227 + (int)x * 5, 60 + (int)y * 5, 5);
                } else cabin_board_text(220, 120, "KÄYTÄ SALASANAA", 1);
                memset(&qr, 0, sizeof qr);
                cabin_board_text(8, 240, "2 AVAA HTTP://192.168.4.1", 2);
                snprintf(line, sizeof line, "SULKEUTUU %u SEKUNNIN KULUTTUA", setup.remaining_seconds);
                cabin_board_text(8, 276, line, 1);
            } else {
                if (health) cabin_board_text(8, 8, "LAITTEEN TILA", 2);
                if (!health) {
                    cabin_view_sensor_t view[CABIN_MAX_SENSORS] = {0};
                    xSemaphoreTake(state_lock, portMAX_DELAY);
                    c = config;
                    for (unsigned i = 0; i < c.sensor_count; i++) {
                        memcpy(view[i].name, c.sensors[i].name, sizeof view[i].name);
                        view[i].valid = sensors[i].valid_seen;
                        view[i].temperature = sensors[i].latest.temperature_c;
                        view[i].humidity = sensors[i].latest.humidity_pct;
                        view[i].age_seconds = now >= sensors[i].last_valid_ms ?
                            (uint32_t)((now - sensors[i].last_valid_ms) / 1000) : 0;
                        view[i].warning = local_warning(&c.sensors[i], &sensors[i].latest);
                        view[i].suspect = (sensors[i].latest.quality_flags & CABIN_SUSPECT) != 0;
                    }
                    xSemaphoreGive(state_lock);
                    cabin_view_values(view, c.sensor_count, page);
                } else {
                    snprintf(line, sizeof line, "KELLO %s%s", (clock.quality == CABIN_CLOCK_SYNCHRONIZED ? "SYNKRONOITU" : clock.quality == CABIN_CLOCK_RTC ? "LAITTEEN KELLO" : "ODOTTAA"), atomic_load(&rtc_failed) ? " KELLOVIRHE" : "");
                    cabin_board_text(8, 45, line, 1);
                    snprintf(line, sizeof line, "WIFI %s", atomic_load(&wifi_up) ? "YHTEYDESSÄ" : "EI YHTEYTTÄ");
                    cabin_board_text(8, 70, line, 2);
                    static const char *states[] = {"ODOTTAA", "KUNNOSSA", "UUSINTA", "TUNNUSVIRHE", "RAJOITETTU", "HYLÄTTY", "ODOTTAA KELLOA", "TILA TÄYNNÄ", "ASETUSVIRHE", "REKISTERÖINTI"};
                    unsigned status = atomic_load(&backend_status);
                    snprintf(line, sizeof line, "PILVI %s", c.local_only ? "PAIKALLINEN" : states[status <= 9 ? status : 2]);
                    cabin_board_text(8, 100, line, 2);
                    unsigned contact = atomic_load(&backend_contact_s);
                    if (contact) {
                        snprintf(line, sizeof line, "PILVIYHTEYS %u S SITTEN", (unsigned)(now / 1000) >= contact ? (unsigned)(now / 1000) - contact : 0);
                        cabin_board_text(8, 124, line, 1);
                    }
                    int mv = cabin_board_battery_mv();
                    if (mv < 0) snprintf(line, sizeof line, "AKKU: EI TIETOA");
                    else snprintf(line, sizeof line, "AKKU %d MV", mv);
                    cabin_board_text(8, 143, line, 2);
                    snprintf(line, sizeof line, "VIESTEJÄ KADONNUT %u", atomic_load(&packets_lost));
                    cabin_board_text(8, 175, line, 1);
                    snprintf(line, sizeof line, "KÄYNNISSÄ %llu S - SYY %d", (unsigned long long)(now / 1000), (int)esp_reset_reason());
                    cabin_board_text(8, 195, line, 1);
                    snprintf(line, sizeof line, "ASETUKSET V%u - VÄLI %u S", c.config_version, c.interval_seconds);
                    cabin_board_text(8, 215, line, 1);
                    if (setup.last_error != ESP_OK) {
                        snprintf(line, sizeof line, "ASETUSVIRHE 0x%X - PIDÄ KEY", (unsigned)setup.last_error);
                        cabin_board_text(8, 235, line, 1);
                    }
                }
                /* Storage diagnostics are filled from the actor's committed view. */
                snprintf(line, sizeof line, "JONO %u RAM %u HÄVIKKI %llu HYL %u",
                    (unsigned)storage.depth, (unsigned)storage.volatile_records,
                    (unsigned long long)storage.loss_count + storage.pending_loss,
                    (unsigned)storage.quarantine_depth);
                if (health) cabin_board_text(8, 255, c.local_only ? "PAIKALLINEN - EI HISTORIAA" : line, 1);
                snprintf(line, sizeof line, "KEY: SEURAAVA %u/%u   PIDÄ 5 S: ASETUKSET", page + 1, c.sensor_count + 3);
                cabin_board_text(8, 283, !c.local_only && !storage.ready ? "MUISTIVIRHE - TARKISTA LAITE" :
                    storage.loss_count || storage.pending_loss ? "TIETOJA KADONNUT - TARKISTA LAITE" :
                    storage.quarantine_depth ? "HYLÄTTYJÄ TIETOJA - TARKISTA LAITE" : line, 1);
            }
            memset(&c, 0, sizeof c);
            memset(&setup, 0, sizeof setup);
            esp_err_t e = cabin_board_flush();
            atomic_store(&display_ready,e==ESP_OK);
            if (e != ESP_OK) ESP_LOGE(TAG, "Display write failed: %s", esp_err_to_name(e));
        }
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

typedef struct {
    char body[8192];
    size_t used;
    bool overflow;
    unsigned retry_after;
    int status;
    esp_err_t result;
} response_t;
static esp_err_t http_event(esp_http_client_event_t *e) {
    response_t *r = e->user_data;
    if (!r) return ESP_OK;
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        size_t n = (size_t)e->data_len;
        if (n >= sizeof r->body - r->used) { r->overflow = true; return ESP_FAIL; }
        memcpy(r->body + r->used, e->data, n);
        r->used += n;
        r->body[r->used] = 0;
    }
    if (e->event_id == HTTP_EVENT_ON_HEADER && strcasecmp(e->header_key, "Retry-After") == 0) {
        char *end;
        unsigned long seconds = strtoul(e->header_value, &end, 10);
        if (*end == 0 && seconds <= 3600) r->retry_after = (unsigned)seconds;
    }
    return ESP_OK;
}
static void request_http(const cabin_config_t *c, const char *path,
                         const char *body, bool authenticated, response_t *response) {
    esp_task_wdt_reset();
    memset(response, 0, sizeof *response);
    response->result = ESP_FAIL;
    char url[320];
    size_t base = strlen(c->endpoint) - strlen("/v1/ingest");
    snprintf(url, sizeof url, "%.*s%s", (int)base, c->endpoint, path);
    esp_http_client_config_t cfg = {.url = url, .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = http_event,
        .user_data = response, .disable_auto_redirect = true, .buffer_size = 2048};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return;
    if (authenticated) {
        char authorization[140];
        snprintf(authorization, sizeof authorization, "Bearer %s", c->token);
        esp_http_client_set_header(client, "Authorization", authorization);
        memset(authorization, 0, sizeof authorization);
    }
    if (body) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_post_field(client, body, (int)strlen(body));
    }
    response->result = esp_http_client_perform(client);
    response->status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    esp_task_wdt_reset();
}
static void failed_response(const response_t *r) {
    if (r->status == 401 || r->status == 403) atomic_store(&backend_status, 3);
    else if (r->status == 429) atomic_store(&backend_status, 4);
    else if (r->status >= 400 && r->status < 500) atomic_store(&backend_status, 5);
    else atomic_store(&backend_status, 2);
    if (!r->overflow) {
        cJSON *j = cabin_json_parse(r->body, sizeof r->body - 1), *code = cJSON_GetObjectItemCaseSensitive(j, "error");
        if (cJSON_IsString(code) && !strcmp(code->valuestring, "quota_exhausted")) atomic_store(&backend_status, 7);
        cJSON_Delete(j);
    }
}
static bool accept_configuration(cabin_config_t *c, const cJSON *j) {
    cabin_config_t next = *c;
    if (!cabin_config_accept(&next, j) || cabin_setup_cloud_save(&next) != ESP_OK) {
        memset(&next, 0, sizeof next);
        atomic_store(&backend_status, 8);
        return false;
    }
    xSemaphoreTake(state_lock, portMAX_DELAY);
    next_config = next;
    configuration_pending = true;
    xSemaphoreGive(state_lock);
    atomic_store(&upload_acknowledged,false);
    /* The acquisition task closes the old configuration's partial windows and
     * preserves deduplication state for unchanged identities before applying. */
    *c = next;
    memset(&next, 0, sizeof next);
    return true;
}
static bool enroll(cabin_config_t *c, response_t *response) {
    cJSON *j = cJSON_CreateObject();
    if (!j) return false;
    cJSON_AddNumberToObject(j, "schema_version", 1);
    cJSON_AddStringToObject(j, "enrollment_token", c->enrollment_token);
    cJSON_AddStringToObject(j, "device_token", c->token);
    cJSON_AddStringToObject(j, "redemption_id", c->redemption_id);
    char *body = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!body) return false;
    atomic_store(&backend_status, 9);
    request_http(c, "/v1/enroll", body, false, response);
    memset(body, 0, strlen(body));
    cJSON_free(body);
    if (response->result != ESP_OK || response->overflow || response->status != 200) {
        failed_response(response);
        return false;
    }
    j = cabin_json_parse(response->body, sizeof response->body - 1);
    cJSON *version = cJSON_GetObjectItemCaseSensitive(j, "schema_version");
    bool ok = cJSON_IsNumber(version) && version->valuedouble == 1 &&
        accept_configuration(c, cJSON_GetObjectItemCaseSensitive(j, "configuration"));
    cJSON_Delete(j);
    if (ok) {
        atomic_store(&backend_contact_s, (unsigned)(millis() / 1000));
        atomic_store(&backend_status, 1);
    } else atomic_store(&backend_status, 8);
    return ok;
}
static bool fetch_configuration(cabin_config_t *c, response_t *response) {
    char path[64];
    if (c->config_version) snprintf(path, sizeof path, "/v1/config?version=%u", c->config_version);
    else strcpy(path, "/v1/config");
    request_http(c, path, NULL, true, response);
    if (response->result == ESP_OK && response->status == 304) {
        atomic_store(&backend_contact_s, (unsigned)(millis() / 1000));
        return true;
    }
    if (response->result != ESP_OK || response->overflow || response->status != 200) {
        failed_response(response);
        return false;
    }
    cJSON *j = cabin_json_parse(response->body, sizeof response->body - 1);
    bool ok = accept_configuration(c, j);
    if (ok) atomic_store(&backend_contact_s, (unsigned)(millis() / 1000));
    cJSON_Delete(j);
    return ok;
}
static bool flush_fresh_window(void) {
    unsigned request = atomic_fetch_add(&flush_requested, 1) + 1;
    uint64_t until = millis() + 2500;
    while (atomic_load(&flush_completed) != request && millis() < until)
        vTaskDelay(pdMS_TO_TICKS(20));
    return atomic_load(&flush_completed) == request;
}
static bool ingest_response(const response_t *response, const cabin_storage_batch_t *batch,
                            bool *progress, bool empty_allowed) {
    *progress = false;
    if (response->result != ESP_OK || response->overflow ||
        (response->status != 200 && response->status != 207)) {
        failed_response(response);
        return false;
    }
    cabin_ack_t acknowledgement;
    if (!cabin_ack_parse(response->body, batch->records, batch->count, &acknowledgement)) {
        atomic_store(&backend_status, 2);
        return false;
    }
    uint16_t acknowledged = acknowledgement.acknowledged, quarantined = acknowledgement.quarantined;
    bool temporary = acknowledgement.retry;
    if (acknowledged || quarantined) {
        if (cabin_storage_finish(batch, acknowledged, quarantined, acknowledgement.reasons, pdMS_TO_TICKS(5000)) == ESP_OK)
            *progress = true;
        else temporary = true; /* Lost local ack remains safely retryable. */
    }
    atomic_store(&backend_status, acknowledgement.quota ? 7 : temporary ? 2 : 1);
    atomic_store(&backend_contact_s, (unsigned)(millis() / 1000));
    bool dated_measurement=false;
    for (unsigned i=0;i<batch->count;i++)
        if ((acknowledged&(1u<<i)) && !strcmp(batch->records[i].boot_id,boot_id) &&
            batch->records[i].wall_start>=0 && batch->records[i].window.measurement_count)
            dated_measurement=true;
    if (!temporary && (dated_measurement || empty_allowed)) atomic_store(&upload_acknowledged,true);
    return !temporary;
}
static char *health_report(const cabin_config_t *c) {
    cabin_storage_health_t s=cabin_storage_health();
    cabin_clock_t clock=clock_snapshot();
    cJSON *j=cJSON_CreateObject();
    if (!j) return NULL;
    cJSON_AddNumberToObject(j,"schema_version",1);
    cJSON_AddStringToObject(j,"gateway_id",c->gateway_id);
    cJSON_AddStringToObject(j,"firmware_version",CABIN_FIRMWARE_VERSION);
    cJSON_AddStringToObject(j,"boot_id",boot_id);
    cJSON_AddNumberToObject(j,"uptime_ms",(double)millis());
    cJSON_AddNumberToObject(j,"queue_depth",s.depth);
    cJSON_AddNumberToObject(j,"queue_capacity",s.capacity);
    if (s.oldest_at>=0) cJSON_AddNumberToObject(j,"oldest_queued_at",(double)s.oldest_at);
    else cJSON_AddNullToObject(j,"oldest_queued_at");
    cJSON_AddNumberToObject(j,"reset_reason",esp_reset_reason());
    cJSON_AddStringToObject(j,"clock_quality",cabin_time_quality_name(clock.quality));
    cJSON_AddBoolToObject(j,"ble_scanning",atomic_load(&ble_ready)&&ble_gap_disc_active());
    cJSON_AddBoolToObject(j,"display_ready",atomic_load(&display_ready));
    cJSON_AddBoolToObject(j,"storage_ready",s.ready);
    cJSON_AddNumberToObject(j,"storage_status",s.status);
    cJSON_AddNumberToObject(j,"data_loss_count",(double)s.loss_count+s.pending_loss);
    cJSON_AddNumberToObject(j,"quarantined_records",s.quarantine_depth);
    uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    cJSON_AddNumberToObject(j,"free_internal_heap_bytes",heap_caps_get_free_size(caps));
    cJSON_AddNumberToObject(j,"minimum_free_internal_heap_bytes",heap_caps_get_minimum_free_size(caps));
    cJSON_AddNumberToObject(j,"largest_internal_block_bytes",heap_caps_get_largest_free_block(caps));
    cabin_ota_report(j);
    char *body=cJSON_PrintUnformatted(j); cJSON_Delete(j);
    return body;
}
static bool poll_health(const cabin_config_t *c,response_t *response) {
    char *body=health_report(c);
    if (!body) return false;
    request_http(c,"/v1/health",body,true,response); cJSON_free(body);
    if (response->result!=ESP_OK || response->overflow || response->status!=200) return false;
    cJSON *j=cabin_json_parse(response->body,sizeof response->body-1);
    const cJSON *schema=cJSON_GetObjectItemCaseSensitive(j,"schema_version");
    bool valid=cJSON_IsNumber(schema)&&schema->valuedouble==1;
    if (valid && cabin_storage_health().ready &&
        cabin_ota_install(c,cJSON_GetObjectItemCaseSensitive(j,"update"))) {
        /* Persist completed windows before a deliberate restart. An incomplete
         * current window remains volatile, just as during an ordinary power cut. */
        flush_fresh_window();
        uint64_t until=millis()+5000;
        do { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(100)); }
        while (cabin_storage_health().volatile_records && millis()<until);
        ESP_LOGI(TAG,"Verified signed update prepared; restarting into candidate slot");
        esp_restart();
    }
    cJSON_Delete(j);
    return valid;
}
typedef struct { char request_id[33]; uint64_t until_ms; } cloud_discovery_session_t;
static void preview_number(cJSON *j, const char *key, double value) {
    if (isfinite(value)) cJSON_AddNumberToObject(j, key, value);
    else cJSON_AddNullToObject(j, key);
}
static char *cloud_discovery_report(const cloud_discovery_session_t *session) {
    cJSON *j = cJSON_CreateObject(), *tags = cJSON_CreateArray();
    if (!j || !tags) { cJSON_Delete(j); cJSON_Delete(tags); return NULL; }
    cJSON_AddNumberToObject(j, "schema_version", 1);
    cJSON_AddItemToObject(j, "candidates", tags);
    bool finished = false;
    if (!session->request_id[0]) cJSON_AddNullToObject(j, "request_id");
    else {
        cJSON_AddStringToObject(j, "request_id", session->request_id);
        cabin_discovery_t *copy = malloc(sizeof *copy);
        if (!copy) { cJSON_Delete(j); return NULL; }
        xSemaphoreTake(state_lock, portMAX_DELAY);
        *copy = discovery;
        xSemaphoreGive(state_lock);
        uint64_t now = millis();
        finished = now >= session->until_ms || copy->until_ms != session->until_ms;
        /* A physical USB scan can replace this one. Never send its candidates
         * under an unrelated cloud request, or stop it when this scan ends. */
        if (copy->until_ms == session->until_ms) for (unsigned i = 0; i < copy->count; ++i) {
            const cabin_candidate_t *tag = &copy->candidates[i];
            uint64_t age = now >= tag->sensor.last_packet_ms ? now - tag->sensor.last_packet_ms : 0;
            if (age > 300000) continue;
            cJSON *item = cJSON_CreateObject();
            if (!item) { free(copy); cJSON_Delete(j); return NULL; }
            cJSON_AddStringToObject(item, "sensor_id", tag->sensor_id);
            preview_number(item, "temperature_c", tag->packet.temperature_c);
            preview_number(item, "humidity_pct", tag->packet.humidity_pct <= 100 ? tag->packet.humidity_pct : NAN);
            cJSON_AddNumberToObject(item, "rssi_dbm", tag->packet.rssi_dbm);
            cJSON_AddNumberToObject(item, "last_packet_age_ms", (double)age);
            cJSON_AddItemToArray(tags, item);
        }
        free(copy);
    }
    cJSON_AddBoolToObject(j, "finished", finished);
    char *body = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return body;
}
static bool poll_cloud_discovery(const cabin_config_t *c, response_t *response,
                                 cloud_discovery_session_t *session, bool *changed) {
    memset(response, 0, sizeof *response);
    char *body = cloud_discovery_report(session);
    if (!body) return false;
    request_http(c, "/v1/discovery", body, true, response);
    cJSON_free(body);
    if (response->result != ESP_OK || response->overflow || response->status != 200) return false;
    cJSON *j = cabin_json_parse(response->body, sizeof response->body - 1);
    cabin_cloud_discovery_command_t command;
    bool valid = cabin_cloud_discovery_command(j, &command);
    cJSON_Delete(j);
    if (!valid) return false;
    *changed = command.configuration_version > c->config_version;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (!command.request_id[0]) {
        if (session->request_id[0] && discovery.until_ms == session->until_ms) cabin_discovery_stop(&discovery);
        memset(session, 0, sizeof *session);
    } else if (strcmp(command.request_id, session->request_id)) {
        if (cabin_discovery_start(&discovery, millis(), command.seconds)) {
            memcpy(session->request_id, command.request_id, sizeof session->request_id);
            session->until_ms = discovery.until_ms;
        }
    }
    xSemaphoreGive(state_lock);
    atomic_store(&backend_contact_s, (unsigned)(millis() / 1000));
    return true;
}
static void upload_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    cabin_storage_batch_t batch;
    response_t response;
    unsigned backoff = 5;
    cabin_upload_schedule_t upload_schedule = {0};
    uint64_t config_at = 0, last_fresh = 0;
    bool recovering = true;
    cloud_discovery_session_t cloud_discovery = {0};
    uint64_t discovery_at = 0;
    unsigned discovery_backoff = 30;
    uint64_t health_at=0;
    unsigned health_backoff=30;
    for (;;) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(200));
        uint64_t now = millis();
        cabin_setup_status_t setup;
        cabin_setup_status(&setup);
        if (setup.active || setup.saving) continue;
        cabin_config_t c = configuration();
        if (!has_config || c.local_only || !atomic_load(&wifi_up)) {
            recovering = true;
            upload_schedule = (cabin_upload_schedule_t){0};
            health_at=config_at=discovery_at=0;
            continue;
        }
        cabin_clock_t clock = clock_snapshot();
        int64_t utc;
        if (!cabin_time_project(&clock, now, &utc)) {
            atomic_store(&backend_status, 6);
            continue; /* Certificate validation is never disabled. */
        }
        if (cabin_config_enrolled(&c) && now >= discovery_at) {
            bool changed = false;
            bool ok = poll_cloud_discovery(&c, &response, &cloud_discovery, &changed);
            if (changed) { config_at = 0; upload_schedule.attempt_at_ms = 0; }
            unsigned delay = cloud_discovery.request_id[0] ? 5 : 30;
            if (ok) discovery_backoff = 30;
            else {
                delay = discovery_backoff;
                discovery_backoff = discovery_backoff < 150 ? discovery_backoff * 2 : 300;
                if (response.status == 401 || response.status == 403) delay = 600;
                if (response.retry_after > delay) delay = response.retry_after;
            }
            discovery_at = millis() + (uint64_t)delay * 1000;
            now = millis();
        }
        if (cabin_config_enrolled(&c) && now>=health_at) {
            bool ok=poll_health(&c,&response);
            unsigned delay=ok?60:health_backoff;
            if (ok) health_backoff=30;
            else health_backoff=health_backoff<150?health_backoff*2:300;
            if (response.status==401||response.status==403) delay=600;
            if (response.retry_after>delay) delay=response.retry_after;
            health_at=millis()+(uint64_t)delay*1000;
            now=millis();
        }
        cabin_storage_health_t before_upload = cabin_storage_health();
        if (!cabin_upload_due(&upload_schedule, now, before_upload.ready, before_upload.depth)) continue;
        upload_schedule.wake_on_records = false;
        memset(&response, 0, sizeof response);
        bool success = false, progress = false;
        if (!cabin_config_enrolled(&c)) {
            success = enroll(&c, &response);
            if (success) config_at = now + (uint64_t)c.interval_seconds * 1000;
        } else {
            /* Current observations precede catch-up; at most one extra partial
             * window per minute while repeated failures are retried. */
            if (recovering && (!last_fresh || now - last_fresh >= 60000)) {
                if (!flush_fresh_window()) {
                    atomic_store(&backend_status, 2);
                    upload_schedule.attempt_at_ms = millis() + 5000;
                    continue; /* Never let backlog win a failed fresh flush. */
                }
                last_fresh = millis();
            }
            bool configured = true;
            if (now >= config_at) {
                configured = fetch_configuration(&c, &response);
                if (configured) config_at = millis() + (uint64_t)c.interval_seconds * 1000;
            }
            if (configured && cabin_storage_batch(&c, &batch, pdMS_TO_TICKS(5000)) == ESP_OK) {
                char *body = cabin_wire_envelope(&c, boot_id, millis(), batch.depth,
                    batch.oldest_at, batch.records, batch.count);
                if (body) {
                    request_http(&c, "/v1/ingest", body, true, &response);
                    cJSON_free(body);
                    success = ingest_response(&response, &batch, &progress, c.sensor_count==0);
                } else atomic_store(&backend_status, 2);
            } else if (configured) atomic_store(&backend_status, 2);
        }
        if (success) backoff = 5;
        else backoff = backoff < 150 ? backoff * 2 : 300;
        cabin_storage_health_t health = cabin_storage_health();
        cabin_upload_result_t schedule_result = {
            .success = success, .progress = progress,
            .acknowledged = atomic_load(&upload_acknowledged),
            .pending_records = health.depth, .interval_seconds = c.interval_seconds,
            .backoff_seconds = backoff, .retry_after_seconds = response.retry_after,
            .http_status = response.status, .jitter_ms = esp_random() % 1000
        };
        cabin_upload_reschedule(&upload_schedule, millis(), &schedule_result);
        recovering = !success || !atomic_load(&upload_acknowledged);
        memset(&c, 0, sizeof c);
    }
}
static void maintenance_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    uint64_t wifi_attempt = 0;
    for (;;) {
        uint64_t now = millis();
        cabin_storage_health_t health=cabin_storage_health();
        cabin_ota_validate(health.ready && atomic_load(&display_ready) && atomic_load(&ble_ready) && ble_gap_disc_active() &&
            now/1000-atomic_load(&acquisition_progress_s)<3,atomic_load(&upload_acknowledged));
        cabin_config_t c = configuration();
        bool setup_busy = cabin_setup_radio_busy();
        if (atomic_load(&ble_ready)) {
            if (setup_busy) {
                if (ble_gap_disc_active()) ble_gap_disc_cancel();
            } else start_scan();
        }
        if (!setup_busy && has_config && c.ssid[0] && !atomic_load(&wifi_up) && now >= wifi_attempt &&
            now/1000>=atomic_load(&wifi_test_until_s)) {
            esp_wifi_connect();
            wifi_attempt = now + 15000;
        }
        if (atomic_exchange(&rtc_write_pending, false)) {
            cabin_clock_t clock = clock_snapshot();
            int64_t utc;
            esp_err_t e = ESP_ERR_INVALID_STATE;
            if (clock.quality == CABIN_CLOCK_SYNCHRONIZED && cabin_time_project(&clock, now, &utc)) {
                /* Invalidate origin first: an interrupted first/updated RTC write
                 * must not promote a partially written calendar on the next boot. */
                nvs_handle_t n;
                e = nvs_open("cabin", NVS_READWRITE, &n);
                if (e == ESP_OK) {
                    e = nvs_set_u8(n, "rtc_utc", 0);
                    if (e == ESP_OK) e = nvs_commit(n);
                    if (e == ESP_OK) e = cabin_board_rtc_write_network(utc / 1000);
                    if (e == ESP_OK) e = nvs_set_u8(n, "rtc_utc", 1);
                    if (e == ESP_OK) e = nvs_commit(n);
                    nvs_close(n);
                }
            }
            atomic_store(&rtc_failed, e != ESP_OK);
        }
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
/* USB diagnostics are available only through the physically attached console.
 * No credentials, SSIDs or setup passwords are included in these responses. */
static void diagnostic_number(cJSON *j, const char *key, double value) {
    if (isfinite(value)) cJSON_AddNumberToObject(j, key, value);
    else cJSON_AddNullToObject(j, key);
}
static void diagnostic_send(cJSON *j) {
    if (!j) return;
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!text) return;
    if (strlen(text) < 8100) {
        flockfile(stdout);
        fprintf(stdout, "\nCABIN %s\n", text);
        fflush(stdout);
        funlockfile(stdout);
    }
    cJSON_free(text);
}
static void diagnostic_reply(const char *kind, const char *operation, const char *message) {
    cJSON *j = cJSON_CreateObject();
    if (!j) return;
    cJSON_AddStringToObject(j, "kind", kind);
    cJSON_AddStringToObject(j, "operation", operation);
    cJSON_AddStringToObject(j, "message", message);
    diagnostic_send(j);
}
static void diagnostic_values(cJSON *j, const cabin_sensor_t *s, uint64_t now) {
    const cabin_reading_t *r = &s->latest;
    diagnostic_number(j, "temperature_c", s->valid_seen ? r->temperature_c : NAN);
    diagnostic_number(j, "humidity_pct", s->valid_seen ? r->humidity_pct : NAN);
    diagnostic_number(j, "pressure_pa", s->valid_seen ? r->pressure_pa : NAN);
    diagnostic_number(j, "battery_mv", s->valid_seen ? r->battery_mv : NAN);
    diagnostic_number(j, "tx_power_dbm", s->valid_seen ? r->tx_power_dbm : NAN);
    diagnostic_number(j, "rssi_dbm", s->valid_seen ? r->rssi_dbm : NAN);
    diagnostic_number(j, "last_measurement_age_ms", s->valid_seen ?
        (double)(now >= s->last_valid_ms ? now - s->last_valid_ms : 0) : NAN);
    /* last_packet_ms can be zero for a packet at boot; valid_seen handles it. */
    diagnostic_number(j, "last_packet_age_ms", s->last_packet_ms || s->valid_seen ?
        (double)(now >= s->last_packet_ms ? now - s->last_packet_ms : 0) : NAN);
    cJSON_AddBoolToObject(j, "stale", !s->valid_seen ||
        (now >= s->last_valid_ms && now - s->last_valid_ms >= 300000));
    cJSON_AddNumberToObject(j, "quality_flags", s->valid_seen ? r->quality_flags :
        CABIN_MISSING_T | CABIN_MISSING_RH | CABIN_MISSING_P | CABIN_MISSING_BAT);
}
static void diagnostic_status(void) {
    cabin_config_t c = configuration();
    cabin_clock_t clock = clock_snapshot();
    cabin_storage_health_t storage = cabin_storage_health();
    cabin_setup_status_t setup;
    cabin_setup_status(&setup);
    cJSON *j = cJSON_CreateObject();
    if (!j) return;
    cJSON_AddStringToObject(j, "kind", "status");
    cJSON_AddStringToObject(j, "firmware_version", CABIN_FIRMWARE_VERSION);
    cabin_ota_report(j);
    cJSON_AddBoolToObject(j,"display_ready",atomic_load(&display_ready));
    cJSON_AddStringToObject(j, "mode", !has_config ? "unconfigured" : c.local_only ? "local" : "cloud");
    cJSON_AddStringToObject(j, "boot_id", boot_id);
    cJSON_AddNumberToObject(j, "uptime_ms", (double)millis());
    cJSON_AddNumberToObject(j, "reset_reason", esp_reset_reason());
    cJSON_AddNumberToObject(j, "registered_count", c.sensor_count);
    cJSON_AddStringToObject(j, "clock_quality", cabin_time_quality_name(clock.quality));
    cJSON_AddBoolToObject(j, "wifi_connected", atomic_load(&wifi_up));
    cJSON_AddBoolToObject(j, "setup_active", setup.active);
    cJSON_AddNumberToObject(j, "setup_remaining_seconds", setup.remaining_seconds);
    cJSON_AddBoolToObject(j, "ble_scanning", atomic_load(&ble_ready) && ble_gap_disc_active());
    cJSON_AddNumberToObject(j, "setup_join_count", atomic_load(&setup_joins));
    cJSON_AddNumberToObject(j, "setup_disconnect_reason", atomic_load(&setup_disconnect_reason));
    cJSON_AddNumberToObject(j, "setup_ip_lease_count", atomic_load(&setup_ip_leases));
    cJSON_AddBoolToObject(j, "cloud_enabled", has_config && !c.local_only);
    cJSON_AddBoolToObject(j, "cloud_enrolled", has_config && cabin_config_enrolled(&c));
    cJSON_AddNumberToObject(j, "backend_status", atomic_load(&backend_status));
    cJSON_AddNumberToObject(j, "queue_depth", storage.depth);
    cJSON_AddNumberToObject(j, "queue_capacity", storage.capacity);
    cJSON_AddNumberToObject(j, "volatile_records", storage.volatile_records);
    cJSON_AddNumberToObject(j, "data_loss_count", (double)storage.loss_count + storage.pending_loss);
    cJSON_AddNumberToObject(j, "quarantined_records", storage.quarantine_depth);
    cJSON_AddBoolToObject(j, "storage_ready", storage.ready);
    cJSON_AddNumberToObject(j, "storage_status", storage.status);
    cJSON_AddNumberToObject(j, "packet_queue_loss", atomic_load(&packets_lost));
    cJSON_AddNumberToObject(j, "free_heap_bytes", esp_get_free_heap_size());
    cJSON_AddNumberToObject(j, "free_psram_bytes", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    cJSON_AddNumberToObject(j, "free_internal_heap_bytes", heap_caps_get_free_size(internal_caps));
    cJSON_AddNumberToObject(j, "minimum_free_internal_heap_bytes", heap_caps_get_minimum_free_size(internal_caps));
    cJSON_AddNumberToObject(j, "largest_internal_block_bytes", heap_caps_get_largest_free_block(internal_caps));
    /* ESP-IDF reports these stack high-water marks in bytes, not words. */
    cJSON_AddNumberToObject(j, "acquisition_stack_free_bytes", uxTaskGetStackHighWaterMark(acquisition_task_handle));
    cJSON_AddNumberToObject(j, "display_stack_free_bytes", display_task_handle?uxTaskGetStackHighWaterMark(display_task_handle):0);
    cJSON_AddNumberToObject(j, "upload_stack_free_bytes", uxTaskGetStackHighWaterMark(upload_task_handle));
    cJSON_AddNumberToObject(j, "maintenance_stack_free_bytes", uxTaskGetStackHighWaterMark(maintenance_task_handle));
    cJSON_AddNumberToObject(j, "usb_stack_free_bytes", uxTaskGetStackHighWaterMark(NULL));
    int mv = cabin_board_battery_mv();
    diagnostic_number(j, "battery_mv", mv < 0 ? NAN : mv);
    memset(&c, 0, sizeof c);
    memset(&setup, 0, sizeof setup);
    diagnostic_send(j);
}
static void diagnostic_candidates(void) {
    cabin_discovery_t *copy = malloc(sizeof *copy);
    if (!copy) { diagnostic_reply("error", "CANDIDATES", "Memory unavailable"); return; }
    xSemaphoreTake(state_lock, portMAX_DELAY);
    *copy = discovery;
    xSemaphoreGive(state_lock);
    uint64_t now = millis();
    cJSON *j = cJSON_CreateObject(), *array = cJSON_CreateArray();
    if (!j || !array) { cJSON_Delete(j); cJSON_Delete(array); free(copy); return; }
    cJSON_AddStringToObject(j, "kind", "candidates");
    cJSON_AddStringToObject(j, "boot_id", boot_id);
    cJSON_AddNumberToObject(j, "uptime_ms", (double)now);
    cJSON_AddBoolToObject(j, "discovering", copy->until_ms > now);
    cJSON_AddNumberToObject(j, "remaining_ms", copy->until_ms > now ? (double)(copy->until_ms - now) : 0);
    cJSON_AddNumberToObject(j, "overflow_packets", copy->overflow);
    cJSON_AddNumberToObject(j, "packet_queue_loss", atomic_load(&packets_lost));
    cJSON_AddItemToObject(j, "sensors", array);
    for (unsigned i = 0; i < copy->count; i++) {
        const cabin_candidate_t *c = &copy->candidates[i];
        cJSON *item = cJSON_CreateObject();
        if (!item) continue;
        cJSON_AddStringToObject(item, "sensor_id", c->sensor_id);
        diagnostic_values(item, &c->sensor, now);
        /* Receiver RSSI progresses with packets, not measurement counters. */
        cJSON_ReplaceItemInObjectCaseSensitive(item, "rssi_dbm", cJSON_CreateNumber(c->packet.rssi_dbm));
        cJSON_ReplaceItemInObjectCaseSensitive(item, "last_packet_age_ms", cJSON_CreateNumber(
            now >= c->sensor.last_packet_ms ? (double)(now - c->sensor.last_packet_ms) : 0));
        cJSON_AddNumberToObject(item, "rssi_min", c->rssi_min);
        cJSON_AddNumberToObject(item, "rssi_max", c->rssi_max);
        cJSON_AddNumberToObject(item, "packet_count", c->packet_count);
        cJSON_AddNumberToObject(item, "measurement_count", c->window.measurement_count);
        cJSON_AddItemToArray(array, item);
    }
    free(copy);
    diagnostic_send(j);
}
static void diagnostic_readings(void) {
    cabin_config_t c;
    cabin_sensor_t copy[CABIN_MAX_SENSORS];
    reception_t rx[CABIN_MAX_SENSORS];
    xSemaphoreTake(state_lock, portMAX_DELAY);
    c = config;
    memcpy(copy, sensors, sizeof copy);
    memcpy(rx, reception, sizeof rx);
    xSemaphoreGive(state_lock);
    uint64_t now = millis();
    cJSON *j = cJSON_CreateObject(), *array = cJSON_CreateArray();
    if (!j || !array) { cJSON_Delete(j); cJSON_Delete(array); return; }
    cJSON_AddStringToObject(j, "kind", "readings");
    cJSON_AddStringToObject(j, "boot_id", boot_id);
    cJSON_AddNumberToObject(j, "uptime_ms", (double)now);
    cJSON_AddItemToObject(j, "sensors", array);
    for (unsigned i = 0; i < c.sensor_count; i++) {
        cJSON *item = cJSON_CreateObject();
        if (!item) continue;
        cJSON_AddStringToObject(item, "sensor_id", c.sensors[i].id);
        cJSON_AddStringToObject(item, "name", c.sensors[i].name);
        diagnostic_values(item, &copy[i], now);
        cJSON_AddNumberToObject(item, "packet_count", rx[i].packets);
        cJSON_AddNumberToObject(item, "measurement_count", rx[i].measurements);
        diagnostic_number(item, "rssi_min", rx[i].packets ? rx[i].minimum : NAN);
        diagnostic_number(item, "rssi_max", rx[i].packets ? rx[i].maximum : NAN);
        cJSON_ReplaceItemInObjectCaseSensitive(item, "rssi_dbm", rx[i].packets ? cJSON_CreateNumber(rx[i].rssi) : cJSON_CreateNull());
        cJSON_ReplaceItemInObjectCaseSensitive(item, "last_packet_age_ms", rx[i].packets ?
            cJSON_CreateNumber(now >= copy[i].last_packet_ms ? (double)(now - copy[i].last_packet_ms) : 0) : cJSON_CreateNull());
        cJSON_AddBoolToObject(item, "local_warning", copy[i].valid_seen &&
            now >= copy[i].last_valid_ms && now - copy[i].last_valid_ms < 300000 &&
            local_warning(&c.sensors[i], &copy[i].latest));
        cJSON_AddItemToArray(array, item);
    }
    memset(&c, 0, sizeof c);
    diagnostic_send(j);
}
static bool diagnostic_apply(cabin_config_t *next) {
    if (cabin_setup_local_save(next) != ESP_OK) return false;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    next_config = *next;
    configuration_pending = true;
    xSemaphoreGive(state_lock);
    uint64_t until = millis() + 3000;
    bool pending = true;
    while (pending && millis() < until) {
        vTaskDelay(pdMS_TO_TICKS(20));
        xSemaphoreTake(state_lock, portMAX_DELAY);
        pending = configuration_pending;
        xSemaphoreGive(state_lock);
    }
    /* Even after a timeout, the committed config remains available on reboot. */
    return !pending;
}
static void diagnostic_command(char *line) {
    if (!strcmp(line, "STATUS") || !strcmp(line, "PING")) diagnostic_status();
    else if (!strcmp(line,"RESTART")) {
        diagnostic_reply("ok","RESTART","Restarting; configuration and journal retained");
        vTaskDelay(pdMS_TO_TICKS(200)); esp_restart();
    } else if (!strcmp(line,"TEST WIFI 90")) {
        atomic_store(&wifi_test_until_s,(unsigned)(millis()/1000)+90);
        esp_wifi_disconnect();
        diagnostic_reply("ok","TEST","Wi-Fi disconnected for 90 seconds; reconnects automatically");
    } else if (!strcmp(line,"TEST WATCHDOG")) {
        diagnostic_reply("ok","TEST","Suspending uploader; watchdog must restart the device within 45 seconds");
        vTaskSuspend(upload_task_handle);
    }
    else if (!strncmp(line, "SETUP ", 6)) {
        const char *error = cabin_setup_usb_configure(line + 6);
        diagnostic_reply(error ? "error" : "ok", "SETUP", error ? error :
            "Settings saved; restarting. Check STATUS after reconnecting to verify Wi-Fi and enrollment.");
    }
    else if (!strcmp(line, "CANDIDATES")) diagnostic_candidates();
    else if (!strcmp(line, "READINGS")) diagnostic_readings();
    else if (!strcmp(line, "STOP")) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        cabin_discovery_stop(&discovery);
        xSemaphoreGive(state_lock);
        diagnostic_reply("ok", "STOP", "Discovery stopped; no sensor registration changed");
    } else if (!strncmp(line, "DISCOVER ", 9)) {
        char *end;
        unsigned long seconds = strtoul(line + 9, &end, 10);
        if (!line[9] || *end || seconds < 1 || seconds > CABIN_DISCOVERY_SECONDS_MAX) {
            diagnostic_reply("error", "DISCOVER", "Choose 1 to 300 seconds"); return;
        }
        xSemaphoreTake(state_lock, portMAX_DELAY);
        cabin_discovery_start(&discovery, millis(), (unsigned)seconds);
        xSemaphoreGive(state_lock);
        diagnostic_reply("ok", "DISCOVER", "Temporary discovery started; candidates are not registered or uploaded");
    } else if (!strcmp(line, "LOCAL")) {
        cabin_config_t c = configuration();
        if (has_config && !c.local_only) {
            diagnostic_reply("error", "LOCAL", "Cloud configuration cannot be replaced through local diagnostics"); return;
        }
        if (!has_config) { memset(&c, 0, sizeof c); c.interval_seconds = 300; }
        c.local_only = true;
        bool ok = diagnostic_apply(&c);
        memset(&c, 0, sizeof c);
        diagnostic_reply(ok ? "ok" : "error", "LOCAL", ok ?
            "Local-only mode saved; no cloud uploads or history recording" :
            "Configuration unavailable or still applying; wait and retry/status");
    } else if (!strncmp(line, "REGISTER ", 9)) {
        char *id = line + 9, *space = strchr(id, ' ');
        if (!space || space - id != 12 || !space[1] || strlen(space + 1) > 48) {
            diagnostic_reply("error", "REGISTER", "Use REGISTER followed by 12-digit uppercase ID and name (1-24 characters, including ÄÖÅäöå)"); return;
        }
        *space = 0;
        char *name = space + 1;
        for (unsigned i = 0; i < 12; i++) if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'A' && id[i] <= 'F'))) {
            diagnostic_reply("error", "REGISTER", "Invalid sensor ID"); return;
        }
        if (!cabin_name_valid(name)) {
            diagnostic_reply("error", "REGISTER", "Use 1-24 printable characters, including ÄÖÅäöå"); return;
        }
        cabin_config_t c = configuration();
        if (!has_config || !c.local_only) {
            diagnostic_reply("error", "REGISTER", "Select LOCAL first; cloud sensor assignments use the owner dashboard"); return;
        }
        xSemaphoreTake(state_lock, portMAX_DELAY);
        const cabin_candidate_t *candidate = cabin_discovery_find(&discovery, id);
        uint64_t now = millis();
        bool recent = candidate && now >= candidate->sensor.last_packet_ms &&
            now - candidate->sensor.last_packet_ms < 300000;
        xSemaphoreGive(state_lock);
        if (!recent) { diagnostic_reply("error", "REGISTER", "Run discovery and select a candidate heard within the last five minutes"); return; }
        int index = sensor_index(&c, id);
        if (index < 0) {
            if (c.sensor_count == CABIN_MAX_SENSORS) { diagnostic_reply("error", "REGISTER", "All five sensor slots are assigned"); return; }
            index = (int)c.sensor_count++;
            memset(&c.sensors[index], 0, sizeof c.sensors[index]);
            strcpy(c.sensors[index].id, id);
            c.sensors[index].display_order = (unsigned)index;
            c.sensors[index].low_temperature_c = c.sensors[index].high_temperature_c = NAN;
            c.sensors[index].high_humidity_pct = NAN;
        }
        strcpy(c.sensors[index].name, name);
        bool ok = diagnostic_apply(&c);
        memset(&c, 0, sizeof c);
        diagnostic_reply(ok ? "ok" : "error", "REGISTER", ok ?
            "Selected sensor saved; waiting for its next new measurement" :
            "Configuration unavailable or still applying; wait and retry/status");
    } else diagnostic_reply("error", "COMMAND", "Commands: STATUS, SETUP json, LOCAL, DISCOVER seconds, CANDIDATES, REGISTER ID Name, READINGS, STOP");
}
static void diagnostic_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    char line[CABIN_SETUP_MAX_BODY + 7];
    unsigned used = 0;
    bool discarded = false;
    for (;;) {
        char ch;
        int got = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
        if (got == 1) {
            if (ch == '\n') {
                line[used] = 0;
                if (discarded) diagnostic_reply("error", "COMMAND", "Command too long or contains control characters");
                else if (used) diagnostic_command(line);
                memset(line, 0, sizeof line);
                used = 0;
                discarded = false;
            } else if (ch != '\r') {
                if ((unsigned char)ch < 32 || (unsigned char)ch > 126 || used >= sizeof line - 1) discarded = true;
                else if (!discarded) line[used++] = ch;
            }
        }
        esp_task_wdt_reset();
    }
}

void app_main(void) {
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    ESP_LOGI(TAG, "Boot reason %d; journal format %u", (int)esp_reset_reason(), CABIN_JOURNAL_FORMAT_VERSION);
    esp_err_t nvs_result = nvs_flash_init(); /* Never erase configuration/history on errors. */
    esp_err_t display_result = cabin_board_init();
    atomic_store(&display_ready,display_result==ESP_OK);
    if (display_result != ESP_OK) {
        ESP_LOGE(TAG, "Board display initialization failed: %s", esp_err_to_name(display_result));
    }
    if (nvs_result != ESP_OK) {
        if (display_result==ESP_OK) {
        cabin_board_clear();
        cabin_board_text(8, 50, "CONFIG STORAGE ERROR", 2);
        cabin_board_text(8, 100, "OWNER RECOVERY REQUIRED", 1);
        cabin_board_text(8, 140, "CONFIG HAS NOT BEEN ERASED", 1);
        cabin_board_flush();
        }
        vTaskDelay(pdMS_TO_TICKS(10000));
        esp_restart(); /* A pending OTA returns to the previous slot. Never erase NVS. */
    }
    cabin_ota_init();
    has_config = cabin_config_load(&config) == ESP_OK;
    ESP_LOGI(TAG, "Configuration load complete: configured %d; main stack minimum free %u",
        (int)has_config, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    if (!has_config) { memset(&config, 0, sizeof config); config.interval_seconds = 300; }
    packets = xQueueCreate(32, sizeof(packet_t));
    records = xQueueCreate(RECORD_QUEUE_CAPACITY, sizeof(cabin_record_t));
    state_lock = xSemaphoreCreateMutex();
    assert(packets && records && state_lock);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    if (has_config && config.ssid[0]) {
        wifi_config_t station = {0};
        memcpy(station.sta.ssid, config.ssid, strlen(config.ssid));
        memcpy(station.sta.password, config.password, strlen(config.password));
        station.sta.pmf_cfg.capable = true;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &station));
        memset(&station, 0, sizeof station);
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE)); /* Powered default; keep RF entropy active. */
    random_id(boot_id); /* Wi-Fi RF is running for ESP32 hardware random entropy. */
    cabin_time_init(&clock_state, boot_id);
    esp_err_t rtc_result = cabin_board_rtc_init();
    if (rtc_result == ESP_OK) {
        nvs_handle_t n;
        uint8_t origin = 0;
        if (nvs_open("cabin", NVS_READONLY, &n) == ESP_OK) {
            nvs_get_u8(n, "rtc_utc", &origin);
            nvs_close(n);
        }
        int64_t utc;
        if (origin == 1) rtc_result = cabin_board_rtc_read(&utc);
        if (origin == 1 && rtc_result == ESP_OK) {
            struct timeval tv = {.tv_sec = utc};
            if (settimeofday(&tv, NULL) == 0)
                cabin_time_set_anchor(&clock_state, millis(), utc * 1000, CABIN_CLOCK_RTC, UINT32_MAX);
            else rtc_result = ESP_FAIL;
        }
    }
    atomic_store(&rtc_failed, rtc_result != ESP_OK);
    ESP_ERROR_CHECK(cabin_storage_start(records));
    ESP_ERROR_CHECK(cabin_setup_init(&config, has_config));
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_set_time_sync_notification_cb(sync_clock);
    esp_sntp_init();
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = ble_synced;
    nimble_port_freertos_init(nimble_host);
    ESP_LOGI(TAG, "Starting tasks: internal free %u, largest block %u, PSRAM free %u",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    assert(xTaskCreate(acquire_task, "acquisition", 12288, NULL, 5, &acquisition_task_handle) == pdPASS);
    if (display_result==ESP_OK)
        assert(xTaskCreate(display_task, "display", 8192, NULL, 3, &display_task_handle) == pdPASS);
    assert(xTaskCreate(upload_task, "https_upload", 32768, NULL, 2, &upload_task_handle) == pdPASS);
    assert(xTaskCreate(maintenance_task, "maintenance", 8192, NULL, 2, &maintenance_task_handle) == pdPASS);
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb.rx_buffer_size = CABIN_SETUP_MAX_BODY + 64;
    usb.tx_buffer_size = 8192;
    if (usb_serial_jtag_driver_install(&usb) == ESP_OK) {
        /* The pinned VFS driver bounds an absent-host transmit wait to 50ms. */
        usb_serial_jtag_vfs_use_driver();
        assert(xTaskCreate(diagnostic_task, "usb_diagnostics", 16384, NULL, 2, NULL) == pdPASS);
    } else ESP_LOGE(TAG, "USB diagnostics unavailable; monitoring continues");
    ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));
}
