#include "link_channel.h"

#include <stdio.h>
#include <string.h>

static void fail(link_channel_t *c) {
    link_channel_end(c);
    c->state = LINK_CHANNEL_FAILED;
}

static void iv_for(uint64_t n, uint8_t iv[LINK_IV_SIZE]) {
    memset(iv, 0, 4);
    for (int i = 0; i < 8; i++) iv[4 + i] = (uint8_t)(n >> (56 - 8 * i));  // big-endian counter
}

bool link_channel_derive_key(const uint8_t link_key[LINK_KEY_SIZE], const uint8_t nonce_d[LINK_NONCE_SIZE],
                             const uint8_t nonce_h[LINK_NONCE_SIZE], const char *device_id, const char *direction,
                             uint8_t out[LINK_KEY_SIZE]) {
    uint8_t salt[2 * LINK_NONCE_SIZE];
    memcpy(salt, nonce_d, LINK_NONCE_SIZE);
    memcpy(salt + LINK_NONCE_SIZE, nonce_h, LINK_NONCE_SIZE);
    char info[96];
    int n = snprintf(info, sizeof(info), "deckpult wifi v1 %s %s", direction, device_id);
    if (n < 0 || n >= (int)sizeof(info)) return false;
    return link_hkdf_sha256(salt, sizeof(salt), link_key, LINK_KEY_SIZE, (const uint8_t *)info, (size_t)n, out,
                            LINK_KEY_SIZE);
}

size_t link_channel_begin(link_channel_t *c, const char *device_id, const uint8_t link_key[LINK_KEY_SIZE],
                          const uint8_t *nonce_d, uint8_t *out) {
    memset(c, 0, sizeof(*c));
    size_t id_len = strlen(device_id);
    if (id_len == 0 || id_len > LINK_DEVICE_ID_MAX) {
        c->state = LINK_CHANNEL_FAILED;
        return 0;
    }
    memcpy(c->device_id, device_id, id_len + 1);
    memcpy(c->link_key, link_key, LINK_KEY_SIZE);
    if (nonce_d) memcpy(c->nonce_d, nonce_d, LINK_NONCE_SIZE);
    else link_random(c->nonce_d, LINK_NONCE_SIZE);
    size_t o = 0;
    memcpy(out, LINK_CHANNEL_MAGIC, 4);
    o += 4;
    out[o++] = (uint8_t)id_len;
    memcpy(out + o, device_id, id_len);
    o += id_len;
    memcpy(out + o, c->nonce_d, LINK_NONCE_SIZE);
    o += LINK_NONCE_SIZE;
    c->state = LINK_CHANNEL_WAIT_HOST;
    return o;
}

bool link_channel_host_hello(link_channel_t *c, const uint8_t *msg, size_t len) {
    if (c->state != LINK_CHANNEL_WAIT_HOST || len != LINK_CHANNEL_HOST_HELLO_SIZE ||
        memcmp(msg, LINK_CHANNEL_MAGIC, 4) != 0) {
        fail(c);
        return false;
    }
    const uint8_t *nonce_h = msg + 4;
    uint8_t k_tx[LINK_KEY_SIZE], k_rx[LINK_KEY_SIZE];
    bool ok = link_channel_derive_key(c->link_key, c->nonce_d, nonce_h, c->device_id, "deck-to-host", k_tx) &&
              link_channel_derive_key(c->link_key, c->nonce_d, nonce_h, c->device_id, "host-to-deck", k_rx);
    if (ok) {
        c->tx = link_aead_new(k_tx);
        c->rx = link_aead_new(k_rx);
    }
    link_wipe(k_tx, sizeof(k_tx));
    link_wipe(k_rx, sizeof(k_rx));
    link_wipe(c->link_key, sizeof(c->link_key));  // only the derived keys are needed from here on
    if (!ok || !c->tx || !c->rx) {
        fail(c);
        return false;
    }
    c->state = LINK_CHANNEL_OPEN;
    return true;
}

bool link_channel_seal(link_channel_t *c, const uint8_t *envelope, size_t len, uint8_t *out) {
    if (c->state != LINK_CHANNEL_OPEN || c->tx_n == UINT64_MAX) return false;
    uint8_t iv[LINK_IV_SIZE];
    iv_for(c->tx_n, iv);
    if (!link_aead_seal(c->tx, iv, envelope, len, out)) {
        fail(c);
        return false;
    }
    c->tx_n++;
    return true;
}

bool link_channel_open(link_channel_t *c, uint8_t *packet, size_t len, size_t *envelope_len) {
    if (c->state != LINK_CHANNEL_OPEN || len < LINK_TAG_SIZE || len > link_channel_max_packet(c, SIZE_MAX / 2) ||
        c->rx_n == UINT64_MAX) {
        fail(c);
        return false;
    }
    uint8_t iv[LINK_IV_SIZE];
    iv_for(c->rx_n, iv);
    if (!link_aead_open(c->rx, iv, packet, len, packet)) {
        fail(c);
        return false;
    }
    c->rx_n++;
    c->authenticated = true;
    *envelope_len = len - LINK_TAG_SIZE;
    return true;
}

size_t link_channel_max_packet(const link_channel_t *c, size_t max_envelope) {
    return c->authenticated ? max_envelope + LINK_TAG_SIZE : LINK_CHANNEL_MAX_FIRST_PACKET;
}

void link_channel_end(link_channel_t *c) {
    link_aead_free(c->tx);
    link_aead_free(c->rx);
    c->tx = c->rx = NULL;
    link_wipe(c->link_key, sizeof(c->link_key));
    link_wipe(c->nonce_d, sizeof(c->nonce_d));
    c->state = LINK_CHANNEL_IDLE;
    c->authenticated = false;
    c->tx_n = c->rx_n = 0;
}
