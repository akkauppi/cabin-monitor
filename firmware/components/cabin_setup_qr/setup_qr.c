#include "cabin_setup_qr.h"
#include "qrcodegen.h"
#include <stdio.h>
#include <string.h>

static const char password_alphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
_Static_assert(sizeof password_alphabet == 33, "Uniform five-bit password alphabet");
_Static_assert(CABIN_SETUP_QR_BUFFER_BYTES == qrcodegen_BUFFER_LEN_FOR_VERSION(3),
               "Version 3 QR storage bound");

void cabin_setup_password(const uint8_t random[8], char out[9]) {
    for (unsigned i = 0; i < CABIN_SETUP_PASSWORD_LENGTH; ++i)
        out[i] = password_alphabet[random[i] & 31];
    out[CABIN_SETUP_PASSWORD_LENGTH] = 0;
}

bool cabin_setup_qr_make(const char *ssid, const char *password, cabin_setup_qr_t *out) {
    memset(out, 0, sizeof *out);
    if (!ssid || !password || strlen(ssid) != 14 || strncmp(ssid, "CABIN-", 6) ||
        strlen(password) != CABIN_SETUP_PASSWORD_LENGTH)
        return false;
    for (unsigned i = 6; i < 14; ++i)
        if (!strchr("0123456789ABCDEF", ssid[i])) return false;
    for (unsigned i = 0; i < CABIN_SETUP_PASSWORD_LENGTH; ++i)
        if (!strchr(password_alphabet, password[i])) return false;

    /* Standard Wi-Fi QR content; the fixed alphabets contain no characters
     * requiring escaping. At 40 bytes it fits version 3, medium ECC. */
    char payload[41];
    uint8_t scratch[CABIN_SETUP_QR_BUFFER_BYTES];
    int length = snprintf(payload, sizeof payload, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    bool ok = length == 40 && qrcodegen_encodeText(payload, scratch, out->data,
        qrcodegen_Ecc_MEDIUM, 3, 3, qrcodegen_Mask_AUTO, false);
    memset(payload, 0, sizeof payload);
    memset(scratch, 0, sizeof scratch);
    if (!ok) memset(out, 0, sizeof *out);
    return ok;
}

unsigned cabin_setup_qr_side(const cabin_setup_qr_t *qr) {
    return qr->data[0] == CABIN_SETUP_QR_SIDE_MAX ? CABIN_SETUP_QR_SIDE_MAX : 0;
}

bool cabin_setup_qr_dark(const cabin_setup_qr_t *qr, unsigned x, unsigned y) {
    unsigned side = cabin_setup_qr_side(qr);
    return x < side && y < side && qrcodegen_getModule(qr->data, (int)x, (int)y);
}
