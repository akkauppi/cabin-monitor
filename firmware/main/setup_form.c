#include "setup.h"
#include "json_guard.h"
#include <ctype.h>
#include <string.h>

static bool field(const cJSON *j, const char *key, char *out, size_t capacity) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(j, key);
    if (!cJSON_IsString(value) || strlen(value->valuestring) >= capacity)
        return false;
    strcpy(out, value->valuestring);
    return true;
}
static bool safe_text(const char *s) {
    for (; *s; ++s)
        if ((unsigned char)*s < 32 || (unsigned char)*s == 127)
            return false;
    return true;
}
static bool token(const char *s) {
    if (strlen(s) != 43)
        return false;
    for (; *s; ++s)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
              (*s >= '0' && *s <= '9') || *s == '-' || *s == '_'))
            return false;
    return true;
}
static bool csrf_equal(const char *a, const char *b) {
    if (strlen(a) != 32 || strlen(b) != 32)
        return false;
    unsigned difference = 0;
    for (unsigned i = 0; i < 32; ++i)
        difference |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return difference == 0;
}
static const char *setup_form(const char *body, const char *csrf,
                             const cabin_config_t *base, bool has_config,
                             cabin_config_t *next, bool *enrollment_new) {
    if (!body || !base || !next || !enrollment_new ||
        strlen(body) > CABIN_SETUP_MAX_BODY)
        return "Asetuslomake on liian suuri tai puutteellinen.";
    cJSON *j = cabin_json_parse(body, CABIN_SETUP_MAX_BODY);
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return "Tarkista asetuslomakkeen tiedot.";
    }
    const char *error = NULL;
    bool new_credential = false;
    char received_csrf[33], endpoint[257], enrollment[65];
    cabin_config_t candidate;
    if (has_config)
        candidate = *base;
    else {
        memset(&candidate, 0, sizeof candidate);
        candidate.interval_seconds = 300;
    }
    const char *names[] = {"ssid", "password", "endpoint", "enrollment", "csrf", "mode"};
    const unsigned fields = sizeof names / sizeof names[0];
    unsigned seen = 0;
    for (const cJSON *child = j->child; child; child = child->next) {
        unsigned found = fields;
        for (unsigned i = 0; i < fields; ++i)
            if (child->string && !strcmp(child->string, names[i]))
                found = i;
        if (found == fields || (seen & (1u << found))) {
            error = "Lomakkeessa on ylimääräisiä tai toistuvia kenttiä.";
            goto done;
        }
        seen |= 1u << found;
    }
    if (csrf && (!field(j, "csrf", received_csrf, sizeof received_csrf) ||
        !csrf_equal(received_csrf, csrf))) {
        error = "Asetusistunto vaihtui. Lataa sivu uudelleen.";
        goto done;
    }
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(j, "mode");
    if (mode) {
        if (!cJSON_IsString(mode) || (strcmp(mode->valuestring, "local") && strcmp(mode->valuestring, "cloud"))) {
            error = "Valitse paikallinen käyttö tai pilvipalvelu.";
            goto done;
        }
        candidate.local_only = !strcmp(mode->valuestring, "local");
    }
    if (candidate.local_only && has_config && !base->local_only) {
        error = "Pilvipalveluun liitettyä laitetta ei voi vaihtaa paikalliseen tilaan ennen tallennettujen tietojen käsittelyä.";
        goto done;
    }
    if (!field(j, "ssid", candidate.ssid, sizeof candidate.ssid) ||
        (!candidate.local_only && !candidate.ssid[0]) ||
        !safe_text(candidate.ssid)) {
        error = "Wi-Fi-verkon nimi saa olla enintään 32 tavua. Pilvitila tarvitsee verkon nimen.";
        goto done;
    }
    if (!field(j, "password", candidate.password, sizeof candidate.password) ||
        !safe_text(candidate.password)) {
        error = "Tarkista Wi-Fi-verkon salasana.";
        goto done;
    }
    size_t password_length = strlen(candidate.password);
    if ((password_length > 0 && password_length < 8) || password_length > 63) {
        /* A raw 64-digit WPA PSK is supported by the SDK, but not by this form. */
        error = "Wi-Fi-salasanan on oltava 8–63 merkkiä. Jätä se tyhjäksi avoimessa verkossa.";
        goto done;
    }
    if (!field(j, "endpoint", endpoint, sizeof endpoint) ||
        !field(j, "enrollment", enrollment, sizeof enrollment)) {
        error = "Anna mittauspalvelun HTTPS-osoite ja käyttöönottotunnus.";
        goto done;
    }
    if (candidate.local_only) {
        if (endpoint[0] || enrollment[0] || (!candidate.ssid[0] && candidate.password[0])) {
            error = "Paikallinen tila ei tarvitse palveluosoitetta tai käyttöönottotunnusta. Jätä salasana tyhjäksi, jos verkon nimi on tyhjä.";
            goto done;
        }
        *next = candidate;
        *enrollment_new = false;
        goto done;
    }
    char normalized[257];
    if (!endpoint[0] && has_config && !base->local_only)
        strcpy(normalized, base->endpoint);
    else if (!cabin_config_endpoint(endpoint, normalized)) {
        error = "Käytä laitepalvelun HTTPS-osoitetta. Sen lopussa voi olla /v1/ingest.";
        goto done;
    }
    if (has_config && !base->local_only && strcmp(normalized, base->endpoint)) {
        error = "Tämän laitteen palveluosoite on lukittu tallennettujen tietojen suojaamiseksi. Säilytä nykyinen osoite.";
        goto done;
    }
    strcpy(candidate.endpoint, normalized);
    if (enrollment[0]) {
        if (!token(enrollment)) {
            error = "Käyttöönottotunnuksessa on oltava täsmälleen 43 merkkiä.";
            goto done;
        }
        if (has_config && base->gateway_id[0]) {
            error = "Laite on jo rekisteröity. Jätä käyttöönottotunnus tyhjäksi verkkoa vaihdettaessa.";
            goto done;
        }
        /* Re-entering the SAME pending credential is a repair, not a new
         * redemption. Preserve the durable proof after a lost HTTP reply. */
        if (!has_config || strcmp(enrollment, base->enrollment_token)) {
            new_credential = true;
            memset(candidate.token, 0, sizeof candidate.token);
            memset(candidate.gateway_id, 0, sizeof candidate.gateway_id);
            memset(candidate.redemption_id, 0, sizeof candidate.redemption_id);
            strcpy(candidate.enrollment_token, enrollment);
            candidate.config_version = 0;
            /* A local-only receiver has no cloud journal to misroute. Keep its
             * explicit registrations on screen until cloud authority replaces
             * them after enrollment; pending enrollment must not journal. */
            if (!has_config || !base->local_only) {
                candidate.sensor_count = 0;
                memset(candidate.sensors, 0, sizeof candidate.sensors);
            }
        }
    } else if (!has_config || base->local_only) {
        error = "Ensimmäinen käyttöönotto tarvitsee omistajan luoman käyttöönottotunnuksen.";
        goto done;
    }
    *next = candidate;
    *enrollment_new = new_credential;
done:
    memset(&candidate, 0, sizeof candidate);
    memset(enrollment, 0, sizeof enrollment);
    cJSON_Delete(j);
    return error;
}

const char *cabin_setup_form(const char *body, const char csrf[33],
                            const cabin_config_t *base, bool has_config,
                            cabin_config_t *next, bool *enrollment_new) {
    if (!csrf) return "Asetusistunto vaihtui. Lataa sivu uudelleen.";
    return setup_form(body, csrf, base, has_config, next, enrollment_new);
}

const char *cabin_setup_usb_form(const char *body, const cabin_config_t *base,
                                bool has_config, cabin_config_t *next,
                                bool *enrollment_new) {
    /* Physical USB is the owner channel. HTTP callers must use the separate
     * CSRF-checking entry point above, even if their session is missing. */
    return setup_form(body, NULL, base, has_config, next, enrollment_new);
}
