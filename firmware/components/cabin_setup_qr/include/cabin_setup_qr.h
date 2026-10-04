#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CABIN_SETUP_PASSWORD_LENGTH 8
#define CABIN_SETUP_QR_SIDE_MAX 29
#define CABIN_SETUP_QR_BUFFER_BYTES 107
#define CABIN_SETUP_QR_QUIET_MODULES 4

typedef struct {
    uint8_t data[CABIN_SETUP_QR_BUFFER_BYTES];
} cabin_setup_qr_t;

/* Supply fresh hardware-random bytes while RF entropy is available. The
 * 32-character alphabet maps uniformly and avoids 0/O and 1/I confusion. */
void cabin_setup_password(const uint8_t random[8], char out[9]);
/* Only accepts the generated CABIN-XXXXXXXX / eight-character password
 * format. No user-entered SSID, escaping ambiguity or heap allocation. */
bool cabin_setup_qr_make(const char *ssid, const char *password, cabin_setup_qr_t *out);
unsigned cabin_setup_qr_side(const cabin_setup_qr_t *qr);
bool cabin_setup_qr_dark(const cabin_setup_qr_t *qr, unsigned x, unsigned y);
