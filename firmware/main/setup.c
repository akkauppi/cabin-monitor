#include "setup.h"
#include "setup_socket.h"
#include "cabin_setup_qr.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SemaphoreHandle_t lock;
static TaskHandle_t task;
static httpd_handle_t server;
static cabin_config_t saved_config;
static cabin_setup_status_t state;
static bool saved_valid, requested, opening, closing_requested;
static uint64_t deadline_ms, restart_ms;
static char csrf[33];
static uint64_t now_ms(void) { return (uint64_t)esp_timer_get_time() / 1000; }

/* No logging of form bodies, credentials, SSIDs, or generated secrets. */
static void random_hex(char *out, unsigned bytes) {
    static const char hex[] = "0123456789abcdef";
    uint8_t raw[16];
    esp_fill_random(raw, bytes);
    for (unsigned i = 0; i < bytes; ++i) {
        out[2 * i] = hex[raw[i] >> 4];
        out[2 * i + 1] = hex[raw[i] & 15];
    }
    out[2 * bytes] = 0;
    memset(raw, 0, sizeof raw);
}
static void random_token(char out[129]) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    uint8_t raw[32];
    esp_fill_random(raw, sizeof raw);
    unsigned bits = 0, value = 0, length = 0;
    for (unsigned i = 0; i < sizeof raw; ++i) {
        value = (value << 8) | raw[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[length++] = alphabet[(value >> bits) & 63];
        }
    }
    if (bits)
        out[length++] = alphabet[(value << (6 - bits)) & 63];
    out[length] = 0;
    memset(raw, 0, sizeof raw);
}

const char *cabin_setup_usb_configure(const char *body) {
    if (!lock) return "Asetustoiminto ei ole vielä valmis.";
    cabin_config_t *next = calloc(1, sizeof *next);
    if (!next) return "Muisti ei ole juuri nyt käytettävissä.";
    xSemaphoreTake(lock, portMAX_DELAY);
    const char *error = NULL;
    bool enrollment_new = false;
    if (opening || closing_requested || state.saving || restart_ms)
        error = "Laite käsittelee asetuksia. Tarkista tila ennen uutta yritystä.";
    else
        error = cabin_setup_usb_form(body, &saved_config, saved_valid, next, &enrollment_new);
    if (!error) {
        state.saving = true;
        if (enrollment_new) {
            random_token(next->token);
            random_hex(next->redemption_id, 16);
        }
        esp_err_t result = cabin_config_save(next);
        state.last_error = result;
        if (result == ESP_OK) {
            requested = false;
            memset(csrf, 0, sizeof csrf);
            restart_ms = now_ms() + 2500;
        } else {
            state.saving = false;
            error = "Asetuksia ei voitu tallentaa. Aiemmat asetukset säilytettiin.";
        }
    }
    xSemaphoreGive(lock);
    memset(next, 0, sizeof *next);
    free(next);
    return error;
}

void cabin_setup_status(cabin_setup_status_t *out) {
    if (!out)
        return;
    memset(out, 0, sizeof *out);
    if (!lock)
        return;
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = state;
    uint64_t now = now_ms();
    out->remaining_seconds = state.active && deadline_ms > now ? (unsigned)((deadline_ms - now + 999) / 1000) : 0;
    xSemaphoreGive(lock);
}
bool cabin_setup_radio_busy(void) {
    if (!lock) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool busy = requested || opening || state.active || state.saving || closing_requested;
    xSemaphoreGive(lock);
    return busy;
}
esp_err_t cabin_setup_cloud_save(const cabin_config_t *config) {
    if (!lock || !config)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (!state.active && !state.saving && !requested && !opening && !closing_requested) {
        result = cabin_config_save(config);
        if (result == ESP_OK) {
            saved_config = *config;
            saved_valid = true;
        }
    }
    xSemaphoreGive(lock);
    return result;
}
esp_err_t cabin_setup_local_save(const cabin_config_t *config) {
    if (!lock || !config || !config->local_only)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (!state.saving && !opening && (!saved_valid || saved_config.local_only)) {
        result = cabin_config_save(config);
        if (result == ESP_OK) {
            saved_config = *config;
            saved_valid = true;
            requested = false;
            if (state.active) {
                /* Invalidate in-flight HTTP forms before handing off server
                 * shutdown; httpd_stop() must not run under this mutex. */
                state.active = false;
                closing_requested = true;
                memset(csrf, 0, sizeof csrf);
            }
        }
    }
    xSemaphoreGive(lock);
    return result;
}
static bool active(void) {
    xSemaphoreTake(lock, portMAX_DELAY);
    bool result = state.active && !state.saving && now_ms() < deadline_ms;
    xSemaphoreGive(lock);
    return result;
}
static esp_err_t socket_open(httpd_handle_t handle, int fd) {
    (void)handle;
    /* AP netif names are valid only after AP startup and can change across
     * stop/start. Never bind an empty name (which means all interfaces). */
    struct ifreq ap_interface = {0};
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (!cabin_setup_socket_allowed(fd) || !active() || !ap ||
        esp_netif_get_netif_impl_name(ap, ap_interface.ifr_name) != ESP_OK ||
        !ap_interface.ifr_name[0] ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ap_interface, sizeof ap_interface))
        return ESP_FAIL;
    return ESP_OK;
}
static bool header_equals(httpd_req_t *request, const char *key, const char *value) {
    char header[100];
    return httpd_req_get_hdr_value_str(request, key, header, sizeof header) == ESP_OK &&
           !strcmp(header, value);
}
static bool request_allowed(httpd_req_t *request, bool mutation) {
    if (!active() || !cabin_setup_socket_allowed(httpd_req_to_sockfd(request)) ||
        !(header_equals(request, "Host", "192.168.4.1") ||
          header_equals(request, "Host", "192.168.4.1:80")))
        return false;
    if (httpd_req_get_hdr_value_len(request, "Sec-Fetch-Site") &&
        !header_equals(request, "Sec-Fetch-Site", "same-origin") &&
        !header_equals(request, "Sec-Fetch-Site", "none"))
        return false;
    if (mutation && (!header_equals(request, "Origin", "http://192.168.4.1") ||
                     !header_equals(request, "Content-Type", "application/json")))
        return false;
    return true;
}
static void headers(httpd_req_t *request) {
    httpd_resp_set_hdr(request, "Cache-Control", "no-store, private");
    httpd_resp_set_hdr(request, "Pragma", "no-cache");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Connection", "close");
}
static esp_err_t respond(httpd_req_t *request, const char *status, const char *message) {
    headers(request);
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    cJSON *object = cJSON_CreateObject();
    if (!object)
        return ESP_ERR_NO_MEM;
    cJSON_AddStringToObject(object, "message", message);
    char *text = cJSON_PrintUnformatted(object);
    cJSON_Delete(object);
    if (!text)
        return ESP_ERR_NO_MEM;
    esp_err_t err = httpd_resp_send(request, text, HTTPD_RESP_USE_STRLEN);
    cJSON_free(text);
    return err;
}
static const char page_start[] =
    "<!doctype html><html lang='fi'><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Mökkimittarin asetukset</title><style>"
    "body{font:17px system-ui,sans-serif;color:#182b29;background:#f3f5f2;margin:0;padding:24px}"
    "main{max-width:480px;margin:auto}h1{font-size:1.8rem}label{display:block;margin-top:20px}"
    "input,select,button{box-sizing:border-box;width:100%;padding:13px;font:inherit;border-radius:6px;"
    "border:1px solid #84948c}button{margin-top:24px;background:#193f35;color:white}"
    "small{display:block;color:#3e5148;margin-top:6px}#status{white-space:pre-wrap}"
    "</style><main><h1>Mökkimittarin asetukset</h1><p>Yhdistä laite mökin Wi-Fi-verkkoon. "
    "Pidä sivu osoitteessa <strong>http://192.168.4.1</strong>. Asetusverkko sulkeutuu kymmenen minuutin kuluttua.</p>"
    "<form id='setup'><input type='hidden' name='csrf' value='";
static const char page_mode[] =
    "'><label>Toimintatapa<select name='mode'>";
static const char page_middle[] =
    "</select></label><small>Paikallinen käyttö ei tarvitse pilvipalvelua eikä tallenna historiaa. "
    "Paikallisen tilan anturit lisätään USB-yhteydellä.</small>"
    "<label>Wi-Fi-verkon nimi<input name='ssid' maxlength='32' autocomplete='off'></label>"
    "<label>Wi-Fi-verkon salasana<input name='password' type='password' maxlength='63' autocomplete='new-password'></label>"
    "<small>Jätä salasana tyhjäksi, jos verkko on avoin. Paikallisessa tilassa myös verkon nimi voi olla tyhjä. "
    "Laitteen tilapäinen asetusverkko käyttää aina salasanaa.</small><div id='cloud'>"
    "<label>Mittauspalvelun HTTPS-osoite<input name='endpoint' type='url' maxlength='240' "
    "placeholder='https://oma-palvelu.workers.dev' autocomplete='off'></label>"
    "<small>Ensimmäinen käyttöönotto: omistajan antama laitepalvelun osoite. "
    "Verkon vaihtaminen: jätä tyhjäksi säilyttääksesi nykyisen osoitteen.</small>"
    "<label>Käyttöönottotunnus<input name='enrollment' type='password' maxlength='43' "
    "autocomplete='off'></label><small>Ensimmäinen käyttöönotto: omistajan antama kertakäyttöinen tunnus. "
    "Jo rekisteröity laite: jätä tyhjäksi säilyttääksesi tunnukset.</small></div>"
    "<button type='submit'>Tallenna ja käynnistä laite uudelleen</button></form>"
    "<p id='status' role='status' aria-live='polite'></p>"
    "<p>Pilvitilassa anturit valitaan ja nimetään omistajan verkkonäkymässä. "
    "Cloudflare-tilin salasanaa ei syötetä tähän.</p>"
    "</main><script nonce='";
static const char page_end[] =
    "'>const form=document.querySelector('form'),status=document.querySelector('#status'),"
    "button=form.querySelector('button'),mode=form.elements.mode;"
    "function selection(){document.querySelector('#cloud').hidden=mode.value==='local';"
    "form.elements.ssid.required=mode.value==='cloud';}mode.addEventListener('change',selection);selection();"
    "form.addEventListener('submit',async event=>{"
    "event.preventDefault();button.disabled=true;status.textContent='Tallennetaan…';try{"
    "const values=Object.fromEntries(new FormData(form));"
    "if(values.mode==='local'){values.endpoint='';values.enrollment='';}"
    "const response=await fetch('/configure',{method:'POST',headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify(values)});const result=await response.json();"
    "status.textContent=result.message;if(!response.ok)button.disabled=false;else form.reset();"
    "}catch{status.textContent='Yhteys sulkeutui. Tarkista laitteen näyttö. Jos laite ei käynnistynyt uudelleen, "
    "liity asetusverkkoon ja avaa tämä sivu uudelleen.';button.disabled=false;}});</script></html>";

static esp_err_t index_page(httpd_req_t *request) {
    if (!request_allowed(request, false))
        return respond(request, "403 Forbidden", "Liity laitteen asetusverkkoon ja avaa http://192.168.4.1.");
    char nonce[33];
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(nonce, csrf, sizeof nonce);
    bool local = !saved_valid || saved_config.local_only;
    xSemaphoreGive(lock);
    char policy[260];
    snprintf(policy, sizeof policy, "default-src 'none'; script-src 'nonce-%s'; style-src 'unsafe-inline'; connect-src 'self'; form-action 'none'; frame-ancestors 'none'; base-uri 'none'", nonce);
    headers(request);
    httpd_resp_set_hdr(request, "Content-Security-Policy", policy);
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    const char *options = local
        ? "<option value='local' selected>Paikallinen käyttö (ei pilvipalvelua)</option><option value='cloud'>Pilvipalvelun käyttöönotto</option>"
        : "<option value='cloud' selected>Pilvipalvelu / Wi-Fi-verkon vaihtaminen</option>";
    const char *parts[] = {page_start, nonce, page_mode, options, page_middle, nonce, page_end};
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; ++i) {
        esp_err_t err = httpd_resp_send_chunk(request, parts[i], HTTPD_RESP_USE_STRLEN);
        if (err != ESP_OK)
            return err;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}
static esp_err_t configure(httpd_req_t *request) {
    if (!request_allowed(request, true))
        return respond(request, "403 Forbidden", "Pyyntö hylättiin. Avaa sivu uudelleen asetusverkossa.");
    if (!request->content_len || request->content_len > CABIN_SETUP_MAX_BODY)
        return respond(request, "413 Content Too Large", "Asetuslomake on liian suuri.");
    char *body = calloc(request->content_len + 1, 1);
    if (!body)
        return respond(request, "503 Service Unavailable", "Muisti ei ole juuri nyt käytettävissä. Yritä uudelleen.");
    size_t received = 0;
    uint64_t until = now_ms() + 4000;
    while (received < request->content_len && now_ms() < until) {
        int count = httpd_req_recv(request, body + received, request->content_len - received);
        if (count <= 0)
            break;
        received += (size_t)count;
    }
    const char *error = NULL;
    if (received != request->content_len || memchr(body, 0, received))
        error = "Lomake on puutteellinen. Lataa sivu ja yritä uudelleen.";
    cabin_config_t base, next;
    bool valid, enrollment_new = false;
    char session_csrf[33];
    xSemaphoreTake(lock, portMAX_DELAY);
    base = saved_config;
    valid = saved_valid;
    memcpy(session_csrf, csrf, sizeof session_csrf);
    xSemaphoreGive(lock);
    if (!error)
        error = cabin_setup_form(body, session_csrf, &base, valid, &next, &enrollment_new);
    memset(body, 0, request->content_len);
    free(body);
    memset(&base, 0, sizeof base);
    if (error) {
        memset(&next, 0, sizeof next);
        return respond(request, "400 Bad Request", error);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!state.active || state.saving || now_ms() >= deadline_ms) {
        xSemaphoreGive(lock);
        memset(&next, 0, sizeof next);
        return respond(request, "409 Conflict", "Asetusaika päättyi. Avaa asetukset pitämällä KEY-painiketta pohjassa.");
    }
    state.saving = true;
    xSemaphoreGive(lock);
    if (enrollment_new) {
        /* Wi-Fi RF is enabled here, providing the documented entropy source.
         * Persist both before any HTTPS enrollment attempt by the main task. */
        random_token(next.token);
        random_hex(next.redemption_id, 16);
    }
    bool local = next.local_only;
    esp_err_t result = cabin_config_save(&next);
    memset(&next, 0, sizeof next);
    xSemaphoreTake(lock, portMAX_DELAY);
    state.last_error = result;
    if (result == ESP_OK)
        restart_ms = now_ms() + 2500;
    else
        state.saving = false;
    xSemaphoreGive(lock);
    if (result != ESP_OK)
        return respond(request, "503 Service Unavailable", "Asetuksia ei voitu tallentaa laitteen muistiin. Aiemmat asetukset säilytettiin. Yritä uudelleen.");
    return respond(request, "200 OK", local
        ? "Tallennettu. Laite käynnistyy paikalliseen tilaan. Lisää anturit USB-yhteydellä. Historiaa ei tallenneta pilveen."
        : "Tallennettu. Laite käynnistyy uudelleen ja yhdistää Wi-Fi-verkkoon sekä mittauspalveluun. Tarkista yhteyden tila näytöltä.");
}

static void close_setup(void) {
    xSemaphoreTake(lock, portMAX_DELAY);
    /* USB can commit after the setup task decides that an AP has expired.
     * Keep the save guard until restart so stale cloud writes remain blocked. */
    if (state.saving || restart_ms) {
        xSemaphoreGive(lock);
        return;
    }
    state.active = false;
    state.saving = false;
    state.remaining_seconds = 0;
    memset(state.password, 0, sizeof state.password);
    memset(csrf, 0, sizeof csrf);
    xSemaphoreGive(lock);
    if (server) {
        httpd_stop(server);
        server = NULL;
    }
    esp_err_t result = esp_wifi_set_mode(WIFI_MODE_STA);
    if (result != ESP_OK) {
        /* Fail closed: stop the radio before retrying station-only mode. Do
         * not leave a setup AP advertised past expiry after a mode error. */
        if (esp_wifi_stop() == ESP_OK && esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK)
            esp_wifi_start();
        xSemaphoreTake(lock, portMAX_DELAY);
        state.last_error = result;
        xSemaphoreGive(lock);
    }
}
static esp_err_t start_setup(void) {
    cabin_setup_status_t next = {0};
    char suffix[9], session_csrf[33];
    /* Generate while STA Wi-Fi is running, before the short stopped interval.
     * Never enable an AP until its fresh WPA2 configuration is installed. */
    random_hex(suffix, 4);
    /* The current RLCD glyph renderer uppercases text. Generate uppercase AP
     * credentials so the displayed password is exactly the Wi-Fi password. */
    for (unsigned i = 0; suffix[i]; ++i)
        if (suffix[i] >= 'a' && suffix[i] <= 'f') suffix[i] -= 'a' - 'A';
    snprintf(next.ssid, sizeof next.ssid, "CABIN-%s", suffix);
    uint8_t password_random[CABIN_SETUP_PASSWORD_LENGTH];
    esp_fill_random(password_random, sizeof password_random);
    cabin_setup_password(password_random, next.password);
    memset(password_random, 0, sizeof password_random);
    random_hex(session_csrf, 16);
    wifi_config_t ap = {0};
    memcpy(ap.ap.ssid, next.ssid, strlen(next.ssid));
    ap.ap.ssid_len = strlen(next.ssid);
    memcpy(ap.ap.password, next.password, strlen(next.password));
    ap.ap.channel = 1;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.pmf_cfg.required = false;
    esp_err_t result = esp_wifi_stop();
    if (result == ESP_OK)
        result = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (result == ESP_OK)
        result = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (result == ESP_OK)
        result = esp_wifi_start();
    if (result == ESP_OK)
        result = esp_wifi_set_ps(WIFI_PS_NONE);
    memset(&ap, 0, sizeof ap);
    if (result != ESP_OK) {
        /* Restore ordinary station operation, never start a default/open AP. */
        if (esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK)
            esp_wifi_start();
        memset(&next, 0, sizeof next);
        return result;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    next.active = true;
    state = next;
    deadline_ms = now_ms() + CABIN_SETUP_TIMEOUT_SECONDS * UINT64_C(1000);
    memcpy(csrf, session_csrf, sizeof csrf);
    xSemaphoreGive(lock);
    memset(&next, 0, sizeof next);
    memset(session_csrf, 0, sizeof session_csrf);
    httpd_config_t options = HTTPD_DEFAULT_CONFIG();
    options.stack_size = 8192;
    options.max_open_sockets = 2;
    options.max_uri_handlers = 2;
    options.recv_wait_timeout = 3;
    options.send_wait_timeout = 3;
    options.lru_purge_enable = true;
    options.open_fn = socket_open;
    result = httpd_start(&server, &options);
    httpd_uri_t index = {.uri = "/", .method = HTTP_GET, .handler = index_page};
    httpd_uri_t save = {.uri = "/configure", .method = HTTP_POST, .handler = configure};
    if (result == ESP_OK)
        result = httpd_register_uri_handler(server, &index);
    if (result == ESP_OK)
        result = httpd_register_uri_handler(server, &save);
    if (result != ESP_OK)
        close_setup();
    return result;
}
static void setup_task(void *unused) {
    (void)unused;
    for (;;) {
        bool open;
        xSemaphoreTake(lock, portMAX_DELAY);
        bool close = closing_requested;
        closing_requested = false;
        open = requested && !state.active && !close;
        requested = false;
        opening = open;
        bool expire = state.active && !state.saving && now_ms() >= deadline_ms;
        bool restart = restart_ms && now_ms() >= restart_ms;
        xSemaphoreGive(lock);
        if (restart)
            esp_restart();
        if (expire || close)
            close_setup();
        if (open) {
            esp_err_t result = start_setup();
            xSemaphoreTake(lock, portMAX_DELAY);
            state.last_error = result;
            opening = false;
            xSemaphoreGive(lock);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
esp_err_t cabin_setup_open(const cabin_config_t *config, bool has_config) {
    if (!lock || !task || !config)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!state.active && !requested && !opening && !closing_requested) {
        saved_config = *config;
        saved_valid = has_config;
        requested = true;
    }
    xSemaphoreGive(lock);
    return ESP_OK;
}
esp_err_t cabin_setup_init(const cabin_config_t *config, bool has_config) {
    if (!config || lock || task)
        return ESP_ERR_INVALID_STATE;
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t ip;
    if (!ap || esp_netif_get_ip_info(ap, &ip) != ESP_OK ||
        ntohl(ip.ip.addr) != UINT32_C(0xc0a80401))
        return ESP_ERR_INVALID_STATE;
    lock = xSemaphoreCreateMutex();
    if (!lock)
        return ESP_ERR_NO_MEM;
    saved_config = *config;
    saved_valid = has_config;
    requested = !has_config;
    if (xTaskCreate(setup_task, "setup", 6144, NULL, 3, &task) != pdPASS) {
        vSemaphoreDelete(lock);
        lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
