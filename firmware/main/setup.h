#pragma once
#include "config.h"
#include <stdbool.h>
#include <stdint.h>
#define CABIN_SETUP_TIMEOUT_SECONDS 600u
#define CABIN_SETUP_MAX_BODY 2048u
typedef struct {
    bool active, saving;
    char ssid[33], password[17];
    unsigned remaining_seconds;
    esp_err_t last_error;
} cabin_setup_status_t;
/* Call once after both default netifs and Wi-Fi initialization/start in STA
 * mode. The setup task opens automatically ONLY when has_config is false.
 * The task briefly restarts Wi-Fi to enable an already-secured WPA2 AP. */
esp_err_t cabin_setup_init(const cabin_config_t *config, bool has_config);
/* Call only after an explicit physical-button action, with current config.
 * An ordinary Wi-Fi failure must never call this. */
esp_err_t cabin_setup_open(const cabin_config_t *config, bool has_config);
void cabin_setup_status(cabin_setup_status_t *status);
/* Reserve the shared radio for the entire requested/open/saving setup session. */
bool cabin_setup_radio_busy(void);
/* Main cloud configuration persistence must use this guard. Refuses while a
 * physical setup session is queued/active/saving, so a stale in-flight cloud
 * response cannot overwrite newly submitted Wi-Fi settings before restart. */
esp_err_t cabin_setup_cloud_save(const cabin_config_t *config);
/* Explicit physically attached USB owner operation. Accepts only a local-only
 * configuration on an unconfigured/local-only bridge, commits it, and closes
 * any current setup session. Never changes an enrolled/pending cloud identity.
 * Retry ESP_ERR_INVALID_STATE after an in-progress AP transition/save ends. */
esp_err_t cabin_setup_local_save(const cabin_config_t *config);
/* Explicit physical USB setup. Saves atomically and schedules a restart;
 * never returns credentials, and preserves an enrolled gateway's identity. */
const char *cabin_setup_usb_configure(const char *body);
/* Pure bounded form validation, also used by the host suite. On success the
 * caller must generate a new device token/redemption ID if enrollment_new.
 * Returns a fixed helpful error string or NULL; never reflects secrets. */
const char *cabin_setup_form(const char *body, const char csrf[33],
                            const cabin_config_t *base, bool has_config,
                            cabin_config_t *next, bool *enrollment_new);
const char *cabin_setup_usb_form(const char *body, const cabin_config_t *base,
                                bool has_config, cabin_config_t *next,
                                bool *enrollment_new);
