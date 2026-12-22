// ECDSA P-256 with SHA-256, for the header of an update file (docs/FIRMWARE-UPDATE.md). fw_signature_mbedtls.c implements it
// with mbedTLS: ESP-IDF's copy on the device, the same version built from source in the simulator and the tests.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW_PUBLIC_KEY_SIZE 65  // uncompressed point: 0x04, x, y
#define FW_SIGNATURE_SIZE 64   // r, s, 32 bytes each, big-endian

bool fw_signature_ok(const uint8_t public_key[FW_PUBLIC_KEY_SIZE], const uint8_t *data, size_t len,
                     const uint8_t signature[FW_SIGNATURE_SIZE]);

#ifdef __cplusplus
}
#endif
