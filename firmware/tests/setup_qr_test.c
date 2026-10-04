#include "cabin_setup_qr.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    static const char alphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    unsigned counts[128] = {0};
    uint8_t random[8];
    char password[9];
    /* Every input byte maps uniformly, without ambiguous glyphs or Wi-Fi QR
     * delimiters. The terminator must survive even an all-ones input. */
    for (unsigned byte = 0; byte < 256; ++byte) {
        memset(random, byte, sizeof random);
        memset(password, 0xff, sizeof password);
        cabin_setup_password(random, password);
        assert(strlen(password) == 8);
        for (unsigned i = 0; i < 8; ++i) assert(strchr(alphabet, password[i]));
        counts[(unsigned char)password[0]]++;
    }
    for (unsigned i = 0; i < 32; ++i) assert(counts[(unsigned char)alphabet[i]] == 8);

    cabin_setup_qr_t qr;
    const char *invalid[][2] = {
        {"CABIN-1234567", "23456789"},
        {"CABIN-123456789", "23456789"},
        {"CABIN-1234567;", "23456789"},
        {"CABIN-1234567a", "23456789"},
        {"CABIN-12345678", "2345678"},
        {"CABIN-12345678", "234567890"},
        {"CABIN-12345678", "2345678;"},
        {"CABIN-12345678", "2345678I"},
    };
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        memset(&qr, 0xff, sizeof qr);
        assert(!cabin_setup_qr_make(invalid[i][0], invalid[i][1], &qr));
        assert(cabin_setup_qr_side(&qr) == 0);
        assert(!cabin_setup_qr_dark(&qr, 0, 0));
    }
    assert(cabin_setup_qr_make("CABIN-12345678", "23456789", &qr));
    assert(cabin_setup_qr_side(&qr) == 29);
    assert(!cabin_setup_qr_dark(&qr, 29, 0));
    assert(!cabin_setup_qr_dark(&qr, 0, 29));

    /* Non-secret fixture, rendered with the on-device scale/quiet zone for
     * an independent barcode decoder. No actual setup credential is saved. */
    FILE *image = fopen("/tmp/cabin-host-tests/setup-wifi.pgm", "wb");
    assert(image);
    unsigned side = (29 + 2 * CABIN_SETUP_QR_QUIET_MODULES) * 5;
    fprintf(image, "P5\n%u %u\n255\n", side, side);
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x) {
            unsigned mx = x / 5, my = y / 5;
            bool dark = mx >= 4 && my >= 4 && cabin_setup_qr_dark(&qr, mx - 4, my - 4);
            assert(fputc(dark ? 0 : 255, image) != EOF);
        }
    assert(fclose(image) == 0);
    puts("Setup password and Wi-Fi QR bounds: PASS");
    return 0;
}
