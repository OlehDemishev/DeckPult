// deck_sha256.h on mbedTLS 3.6 (ESP-IDF's copy on the device; the same version from source on the desktop).
#include "deck_sha256.h"

#include <stdlib.h>
#include <string.h>

#include "mbedtls/sha256.h"

struct deck_sha256 {
    mbedtls_sha256_context ctx;
    bool ok;
};

deck_sha256_t *deck_sha256_new(void) {
    deck_sha256_t *h = calloc(1, sizeof(*h));
    if (!h) return NULL;
    mbedtls_sha256_init(&h->ctx);
    h->ok = mbedtls_sha256_starts(&h->ctx, 0) == 0;
    return h;
}

void deck_sha256_update(deck_sha256_t *h, const uint8_t *data, size_t len) {
    if (h->ok && len) h->ok = mbedtls_sha256_update(&h->ctx, data, len) == 0;
}

bool deck_sha256_finish(deck_sha256_t *h, uint8_t out[DECK_SHA256_SIZE]) {
    bool ok = h->ok && mbedtls_sha256_finish(&h->ctx, out) == 0;
    if (!ok) memset(out, 0, DECK_SHA256_SIZE);
    deck_sha256_free(h);
    return ok;
}

void deck_sha256_free(deck_sha256_t *h) {
    if (!h) return;
    mbedtls_sha256_free(&h->ctx);
    free(h);
}
