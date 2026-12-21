// Bluetooth data link bytes (docs/LINK.md, "Bluetooth"): the frames of the USB section on two GATT byte streams, RX
// (host -> deck, written in pieces) and TX (deck -> host, notified in pieces of at most ATT MTU - 3). Plain C without
// NimBLE, so the simulator tests it; hw/ble_hid.c runs it on the device.
//
// Two sides, two tasks:
// - The BLE side (NimBLE host task) opens and closes the transport and feeds received pieces to the streaming frame
//   decoder. Whole envelopes go to a bounded single-producer / single-consumer inbox; nothing here waits.
// - The loop side (loop task) takes transport changes and envelopes (link_ble_poll) and owns TX: a bounded ring of
//   whole frames, sent piece by piece (link_ble_pump) as far as the stack takes them now.
//
// Generations: every open and every close bumps a generation, published together with the up bit in one word. Each
// envelope carries the generation it was received in; the loop side acts on a change (down, then up: also when a fast
// reconnect skipped a state it never saw) and drops envelopes of any other generation, so nothing of an old connection
// reaches a new session. TX is emptied on every change, so nothing queued for one connection goes out on the next.
//
// A TX piece never spans two frames: a lost piece then costs exactly one frame (the decoder sees one bad piece).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_BLE_INBOX 8          // envelopes waiting for loop()
#define LINK_BLE_MIN_MTU 23       // ATT default; a smaller value is treated as this
#define LINK_BLE_MAX_PIECE 512    // ATT attribute value limit
#define LINK_BLE_MAX_ENVELOPE 512 // largest envelope the deck sends (LINK_MAX_SEND, link_session.h)
// Largest frame link_ble_send() queues: link_frame_max_size(LINK_BLE_MAX_ENVELOPE).
#define LINK_BLE_FRAME_MAX \
    (LINK_BLE_MAX_ENVELOPE + LINK_CRC_SIZE + (LINK_BLE_MAX_ENVELOPE + LINK_CRC_SIZE) / 254 + 3)
#define LINK_BLE_TX_HEADER 2      // each queued frame: 2-byte length, then the frame (length 0: the next large one)
#define LINK_BLE_BIG_MAX 4        // large envelopes waiting (link_ble_send_owned)

typedef struct {
    uint8_t *data;  // from the decoder's allocator; the loop side releases it
    uint32_t len, cap;
    uint32_t gen;   // generation it was received in
} link_ble_envelope_t;

// What a piece function reports (link_ble_pump).
typedef enum {
    LINK_BLE_PIECE_SENT,    // taken by the stack
    LINK_BLE_PIECE_BUSY,    // no buffer now: try the same piece again later
    LINK_BLE_PIECE_FAILED,  // refused for good: the rest of this frame is skipped (one lost frame)
    LINK_BLE_PIECE_GONE,    // no connection: stop; the close follows
} link_ble_piece_result_t;
typedef link_ble_piece_result_t (*link_ble_piece_fn)(void *ctx, const uint8_t *piece, size_t len);

typedef struct {
    void *ctx;
    void (*transport)(void *ctx, bool up);                            // down is always reported before the next up
    void (*envelope)(void *ctx, const uint8_t *data, size_t len);     // `data` stays the link's
} link_ble_sink_t;

typedef struct {
    // BLE side only.
    link_frame_decoder_t decoder;
    uint32_t gen;
    bool up;
    uint32_t inbox_head;  // written by the BLE side (atomic), read by the loop side
    // Shared: (generation << 1) | up, written by the BLE side (atomic).
    uint32_t state;
    link_ble_envelope_t inbox[LINK_BLE_INBOX];
    // Loop side only.
    uint32_t inbox_tail;  // written by the loop side (atomic), read by the BLE side
    uint32_t loop_state;  // the state the loop side acted on last
    uint8_t *ring;        // TX: queued frames, each with LINK_BLE_TX_HEADER length bytes
    size_t ring_size;
    size_t head, tail;    // TX byte counters (position = counter % ring_size)
    size_t frame_left;    // bytes of the frame at `tail` still to send (0: a header comes next)
    uint8_t scratch[LINK_BLE_FRAME_MAX];
    // Large envelopes, framed piece by piece while they are sent; the ring holds a marker at their place.
    struct {
        uint8_t *data;
        size_t len;
    } big[LINK_BLE_BIG_MAX];
    uint32_t big_head, big_tail;
    bool big_sending;            // the large envelope at big_tail is being sent through `writer`
    link_frame_writer_t writer;
    // Counters, for logs and tests. Written by one side each.
    uint32_t rx_dropped;  // BLE side: envelopes dropped because the inbox was full
    uint32_t rx_ignored;  // BLE side: pieces while the transport was down
    uint32_t stale;       // loop side: envelopes of another generation, dropped
    uint32_t tx_frames;   // loop side: frames queued
    uint32_t tx_refused;  // loop side: envelopes not queued (down, too long, ring full)
    uint32_t tx_pieces;   // loop side: pieces taken by the stack
    uint32_t tx_busy;     // loop side: pieces that found no buffer (retried)
    uint32_t tx_failed;   // loop side: frames cut short by a refused piece
} link_ble_t;

// `alloc`: memory for received envelopes (the shared receive budget on the device; NULL = malloc). `ring` of
// `ring_size` bytes holds queued TX frames (at least LINK_BLE_TX_HEADER + LINK_BLE_FRAME_MAX; only the largest power of
// two that fits is used). Call before either side runs.
void link_ble_init(link_ble_t *b, const link_alloc_t *alloc, uint8_t *ring, size_t ring_size);

// ---- BLE side (one task) --------------------------------------------------------------------------------------------
// The transport is there: the link is encrypted and authenticated and the host subscribed to TX. No-op if open.
void link_ble_open(link_ble_t *b);
// Disconnected or unsubscribed. Forgets a half-received frame (and frees its buffer). No-op if closed.
void link_ble_close(link_ble_t *b);
// One piece written to RX. Ignored while closed.
void link_ble_rx(link_ble_t *b, const uint8_t *piece, size_t len);

// ---- Loop side (one task) -------------------------------------------------------------------------------------------
// Acts on transport changes (empties TX on each), then hands out up to `max` envelopes of the current generation.
void link_ble_poll(link_ble_t *b, size_t max, const link_ble_sink_t *sink);
bool link_ble_loop_up(const link_ble_t *b);
// Frames one envelope and queues it whole. False if the transport is down (as last polled), the envelope is longer
// than LINK_BLE_MAX_ENVELOPE or the ring has no room: the message is then lost (never sent twice).
bool link_ble_send(link_ble_t *b, const uint8_t *envelope, size_t len);
// Queues a large envelope (malloc'd, up to LINK_MAX_ENVELOPE) without copying it; frees it once sent or dropped,
// also when it returns false (down, more than LINK_BLE_BIG_MAX waiting, no room for the marker).
bool link_ble_send_owned(link_ble_t *b, uint8_t *envelope, size_t len);
// Sends up to `max_pieces` pieces of at most `mtu` - 3 bytes, never across a frame boundary. Stops at the first piece
// the stack cannot take, and when the transport changed since the last poll. Returns the pieces sent.
size_t link_ble_pump(link_ble_t *b, size_t mtu, size_t max_pieces, link_ble_piece_fn fn, void *ctx);
size_t link_ble_tx_queued(const link_ble_t *b);  // bytes waiting in TX (headers included); 0 = nothing to send
// Releases what the inbox still holds and the decoder's buffer. Only when neither side runs any more.
void link_ble_free(link_ble_t *b);

#ifdef __cplusplus
}
#endif
