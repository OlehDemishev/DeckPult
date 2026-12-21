// link_crypto.h on mbedTLS 3.6 (ESP-IDF's copy on the device; the same version from source on the desktop).
#include "link_crypto.h"

#include <stdlib.h>
#include <string.h>

#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

#if defined(ESP_PLATFORM)
#include <esp_random.h>
#else
#include <stdlib.h>  // arc4random_buf (macOS, BSD, glibc >= 2.36)
#endif

struct link_aead {
    mbedtls_gcm_context gcm;
};

bool link_hkdf_sha256(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, const uint8_t *info,
                      size_t info_len, uint8_t *out, size_t out_len) {
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return md && mbedtls_hkdf(md, salt, salt_len, ikm, ikm_len, info, info_len, out, out_len) == 0;
}

link_aead_t *link_aead_new(const uint8_t key[LINK_KEY_SIZE]) {
    link_aead_t *a = calloc(1, sizeof(*a));
    if (!a) return NULL;
    mbedtls_gcm_init(&a->gcm);
    if (mbedtls_gcm_setkey(&a->gcm, MBEDTLS_CIPHER_ID_AES, key, LINK_KEY_SIZE * 8) != 0) {
        link_aead_free(a);
        return NULL;
    }
    return a;
}

void link_aead_free(link_aead_t *a) {
    if (!a) return;
    mbedtls_gcm_free(&a->gcm);  // zeroises the context
    free(a);
}

bool link_aead_seal(link_aead_t *a, const uint8_t iv[LINK_IV_SIZE], const uint8_t *in, size_t len, uint8_t *out) {
    return mbedtls_gcm_crypt_and_tag(&a->gcm, MBEDTLS_GCM_ENCRYPT, len, iv, LINK_IV_SIZE, NULL, 0, in, out,
                                     LINK_TAG_SIZE, out + len) == 0;
}

bool link_aead_open(link_aead_t *a, const uint8_t iv[LINK_IV_SIZE], const uint8_t *in, size_t len, uint8_t *out) {
    if (len < LINK_TAG_SIZE) return false;
    size_t n = len - LINK_TAG_SIZE;
    // The tag is copied first: with out == in, decryption overwrites the bytes before it, not the tag itself, but a
    // copy keeps that independent of mbedTLS internals.
    uint8_t tag[LINK_TAG_SIZE];
    memcpy(tag, in + n, LINK_TAG_SIZE);
    // mbedtls_gcm_auth_decrypt checks the tag in constant time and wipes `out` on a mismatch.
    return mbedtls_gcm_auth_decrypt(&a->gcm, n, iv, LINK_IV_SIZE, NULL, 0, tag, LINK_TAG_SIZE, in, out) == 0;
}

void link_random(uint8_t *out, size_t len) {
#if defined(ESP_PLATFORM)
    esp_fill_random(out, len);  // hardware RNG; true random while Wi-Fi or Bluetooth is on (they are, here)
#else
    arc4random_buf(out, len);
#endif
}

void link_wipe(void *p, size_t len) { mbedtls_platform_zeroize(p, len); }
