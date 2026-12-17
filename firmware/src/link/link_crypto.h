// The few crypto primitives the Wi-Fi link needs (docs/LINK.md, "Handshake and encryption"), behind a small interface.
// link_crypto_mbedtls.c implements it with mbedTLS: the copy in ESP-IDF on the device (AES in hardware), the same
// mbedTLS version built from source in the simulator and the host tests. link_random() is the platform's: the
// hardware RNG on the device, the OS on the desktop.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_KEY_SIZE 32
#define LINK_NONCE_SIZE 32   // handshake nonces
#define LINK_IV_SIZE 12      // AES-GCM nonce: 4 zero bytes + 8-byte counter
#define LINK_TAG_SIZE 16

// HKDF-SHA256 (RFC 5869). False only if the library fails.
bool link_hkdf_sha256(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, const uint8_t *info,
                      size_t info_len, uint8_t *out, size_t out_len);

// AES-256-GCM with one key, no additional data, 16-byte tag after the ciphertext.
typedef struct link_aead link_aead_t;
link_aead_t *link_aead_new(const uint8_t key[LINK_KEY_SIZE]);  // NULL: out of memory or library error
void link_aead_free(link_aead_t *a);                           // wipes the key schedule; NULL is fine
// out (len + LINK_TAG_SIZE bytes) may be the same buffer as in.
bool link_aead_seal(link_aead_t *a, const uint8_t iv[LINK_IV_SIZE], const uint8_t *in, size_t len, uint8_t *out);
// in = ciphertext + tag (len bytes, at least LINK_TAG_SIZE); out (len - LINK_TAG_SIZE bytes) may be the same buffer.
// False if the tag does not match; out is then wiped.
bool link_aead_open(link_aead_t *a, const uint8_t iv[LINK_IV_SIZE], const uint8_t *in, size_t len, uint8_t *out);

void link_random(uint8_t *out, size_t len);
// Overwrites secrets so the compiler cannot drop the stores.
void link_wipe(void *p, size_t len);

#ifdef __cplusplus
}
#endif
