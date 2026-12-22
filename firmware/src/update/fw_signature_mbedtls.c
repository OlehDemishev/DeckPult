#include "fw_signature.h"

#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/sha256.h"

bool fw_signature_ok(const uint8_t public_key[FW_PUBLIC_KEY_SIZE], const uint8_t *data, size_t len,
                     const uint8_t signature[FW_SIGNATURE_SIZE]) {
    uint8_t hash[32];
    if (mbedtls_sha256(data, len, hash, 0) != 0) return false;
    mbedtls_ecp_group group;
    mbedtls_ecp_point key;
    mbedtls_mpi r, s;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&key);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    bool ok = mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_point_read_binary(&group, &key, public_key, FW_PUBLIC_KEY_SIZE) == 0 &&
              mbedtls_ecp_check_pubkey(&group, &key) == 0 &&
              mbedtls_mpi_read_binary(&r, signature, FW_SIGNATURE_SIZE / 2) == 0 &&
              mbedtls_mpi_read_binary(&s, signature + FW_SIGNATURE_SIZE / 2, FW_SIGNATURE_SIZE / 2) == 0 &&
              mbedtls_ecdsa_verify(&group, hash, sizeof(hash), &key, &r, &s) == 0;
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&key);
    mbedtls_ecp_group_free(&group);
    return ok;
}
