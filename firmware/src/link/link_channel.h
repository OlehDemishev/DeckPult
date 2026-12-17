// The deck's side of the encrypted Wi-Fi channel (docs/LINK.md, "Handshake and encryption"). Plain C on top of
// link_crypto.h; the firmware runs it on the Wi-Fi task, the tests against tests/link-vectors.json.
//
//   deck -> host   "DPW1" | len(device_id) | device_id | nonce_d     link_channel_deck_hello()
//   host -> deck   "DPW1" | nonce_h                                  link_channel_host_hello()
//   then one AES-256-GCM packet per WebSocket message each way       link_channel_seal() / link_channel_open()
//
// Any failure is final: the caller ends the connection without telling the other side why.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_crypto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_CHANNEL_MAGIC "DPW1"
#define LINK_DEVICE_ID_MAX 39                                        // proto/deckpult.options: device_id max_size 40
#define LINK_CHANNEL_DECK_HELLO_MAX (4 + 1 + LINK_DEVICE_ID_MAX + LINK_NONCE_SIZE)
#define LINK_CHANNEL_HOST_HELLO_SIZE (4 + LINK_NONCE_SIZE)
// Until the first packet from the host decrypts, nobody has shown the key: anything longer than this is refused before
// a buffer is allocated for it (a HelloAck is a few hundred bytes).
#define LINK_CHANNEL_MAX_FIRST_PACKET 1024

typedef enum {
    LINK_CHANNEL_IDLE,          // nothing sent yet
    LINK_CHANNEL_WAIT_HOST,     // deck hello sent
    LINK_CHANNEL_OPEN,          // keys derived; packets flow
    LINK_CHANNEL_FAILED,        // something was wrong: close the connection
} link_channel_state_t;

typedef struct {
    link_channel_state_t state;
    bool authenticated;  // a packet from the host decrypted
    char device_id[LINK_DEVICE_ID_MAX + 1];
    uint8_t link_key[LINK_KEY_SIZE];
    uint8_t nonce_d[LINK_NONCE_SIZE];
    link_aead_t *tx, *rx;  // deck-to-host, host-to-deck
    uint64_t tx_n, rx_n;   // packet counters per direction
} link_channel_t;

// Starts a connection: writes the deck hello into out (LINK_CHANNEL_DECK_HELLO_MAX bytes) and returns its length, or 0
// for a bad device id. `nonce_d` NULL = 32 fresh random bytes (tests pass fixed ones).
size_t link_channel_begin(link_channel_t *c, const char *device_id, const uint8_t link_key[LINK_KEY_SIZE],
                          const uint8_t *nonce_d, uint8_t *out);
// The host's answer. False (and FAILED) unless it is exactly "DPW1" + 32 bytes and the keys could be made.
bool link_channel_host_hello(link_channel_t *c, const uint8_t *msg, size_t len);
// Encrypts an envelope into out (len + LINK_TAG_SIZE bytes; may be the same buffer as envelope).
bool link_channel_seal(link_channel_t *c, const uint8_t *envelope, size_t len, uint8_t *out);
// Decrypts a packet in place; *envelope_len = len - LINK_TAG_SIZE. False (and FAILED) if it does not decrypt or the
// channel is not open; the first success sets `authenticated`.
bool link_channel_open(link_channel_t *c, uint8_t *packet, size_t len, size_t *envelope_len);
// Largest packet accepted now: LINK_CHANNEL_MAX_FIRST_PACKET before authentication, else `max_envelope` + tag.
size_t link_channel_max_packet(const link_channel_t *c, size_t max_envelope);
// Ends the connection and wipes keys and nonces.
void link_channel_end(link_channel_t *c);

// key(direction) from docs/LINK.md; direction is "deck-to-host" or "host-to-deck". Exposed for the golden tests.
bool link_channel_derive_key(const uint8_t link_key[LINK_KEY_SIZE], const uint8_t nonce_d[LINK_NONCE_SIZE],
                             const uint8_t nonce_h[LINK_NONCE_SIZE], const char *device_id, const char *direction,
                             uint8_t out[LINK_KEY_SIZE]);

#ifdef __cplusplus
}
#endif
