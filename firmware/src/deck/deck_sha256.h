// SHA-256 for uploaded icons (docs/EDITOR.md: an icon's id is the start of the SHA-256 of its file). Streaming, so an
// icon is hashed chunk by chunk as it goes to flash. deck_sha256_mbedtls.c implements it with mbedTLS: ESP-IDF's copy on
// the device (SHA in hardware), the same version built from source in the simulator and the host tests.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DECK_SHA256_SIZE 32

typedef struct deck_sha256 deck_sha256_t;

deck_sha256_t *deck_sha256_new(void);  // NULL: out of memory or library error
void deck_sha256_update(deck_sha256_t *h, const uint8_t *data, size_t len);
// Writes the digest and frees `h`. False if the library failed (the digest is then zero).
bool deck_sha256_finish(deck_sha256_t *h, uint8_t out[DECK_SHA256_SIZE]);
void deck_sha256_free(deck_sha256_t *h);  // without a digest; NULL is fine

#ifdef __cplusplus
}
#endif
