#include "link_ble.h"

#include <stdlib.h>
#include <string.h>

#include "link_session.h"  // LINK_MAX_SEND

_Static_assert(LINK_BLE_MAX_ENVELOPE >= LINK_MAX_SEND, "every envelope the deck sends must fit a Bluetooth frame");
_Static_assert(LINK_BLE_FRAME_MAX < 65536, "the TX length header has 2 bytes");

// The two sides run on different tasks: the state word and the inbox indices are published with release stores and
// read with acquire loads (GCC / Clang builtins, the same in C and C++ and on the ESP32's cores).
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

void link_ble_init(link_ble_t *b, const link_alloc_t *alloc, uint8_t *ring, size_t ring_size) {
    memset(b, 0, sizeof(*b));
    link_frame_decoder_init(&b->decoder, alloc, LINK_MAX_ENVELOPE);
    b->ring = ring;
    // A power of two, so positions (counter % size) stay continuous when the byte counters wrap around.
    b->ring_size = 1;
    while (b->ring_size <= ring_size / 2) b->ring_size *= 2;
    if (!ring_size) b->ring_size = 0;
}

// ---- BLE side -------------------------------------------------------------------------------------------------------

static void publish(link_ble_t *b) {
    b->gen = (b->gen + 1) & 0x7FFFFFFFu;  // 31 bits: the state word has room for no more
    STORE(&b->state, (b->gen << 1) | (b->up ? 1u : 0u));
}

void link_ble_open(link_ble_t *b) {
    if (b->up) return;
    link_frame_decoder_free(&b->decoder);  // nothing of an earlier connection is continued
    b->up = true;
    publish(b);
}

void link_ble_close(link_ble_t *b) {
    if (!b->up) return;
    link_frame_decoder_free(&b->decoder);  // a half-received frame holds receive budget
    b->up = false;
    publish(b);
}

static bool got_frame(void *ctx, uint8_t *data, size_t len, size_t capacity) {
    link_ble_t *b = (link_ble_t *)ctx;
    uint32_t head = b->inbox_head;
    if (head - LOAD(&b->inbox_tail) >= LINK_BLE_INBOX) {
        b->rx_dropped++;
        return false;  // the decoder reuses the buffer
    }
    link_ble_envelope_t *e = &b->inbox[head % LINK_BLE_INBOX];
    e->data = data;
    e->len = (uint32_t)len;
    e->cap = (uint32_t)capacity;
    e->gen = b->gen;
    STORE(&b->inbox_head, head + 1);
    return true;  // the loop side releases it
}

void link_ble_rx(link_ble_t *b, const uint8_t *piece, size_t len) {
    if (!b->up) {
        b->rx_ignored++;
        return;
    }
    link_frame_decoder_feed(&b->decoder, piece, len, got_frame, b);
}

// ---- Loop side ------------------------------------------------------------------------------------------------------

static void big_drop_all(link_ble_t *b) {
    while (b->big_tail != b->big_head) {
        free(b->big[b->big_tail % LINK_BLE_BIG_MAX].data);
        b->big[b->big_tail++ % LINK_BLE_BIG_MAX].data = NULL;
    }
    b->big_sending = false;
}

static void tx_clear(link_ble_t *b) {
    b->tail = b->head;
    b->frame_left = 0;
    big_drop_all(b);
}

static uint32_t gen_of(uint32_t state) { return state >> 1; }

// Down before up, whatever the BLE side went through in between.
static void sync(link_ble_t *b, const link_ble_sink_t *sink) {
    uint32_t now = LOAD(&b->state);
    if (now == b->loop_state) return;
    bool was_up = b->loop_state & 1u;
    b->loop_state = now;
    tx_clear(b);
    if (was_up && sink->transport) sink->transport(sink->ctx, false);
    if ((now & 1u) && sink->transport) sink->transport(sink->ctx, true);
}

bool link_ble_loop_up(const link_ble_t *b) { return b->loop_state & 1u; }

void link_ble_poll(link_ble_t *b, size_t max, const link_ble_sink_t *sink) {
    sync(b, sink);
    for (size_t i = 0; i < max; i++) {
        uint32_t tail = b->inbox_tail;
        if (tail == LOAD(&b->inbox_head)) break;
        link_ble_envelope_t e = b->inbox[tail % LINK_BLE_INBOX];
        STORE(&b->inbox_tail, tail + 1);
        // Newer than what the loop side acted on: the BLE side published that generation before this envelope.
        if (e.gen != gen_of(b->loop_state)) sync(b, sink);
        if (e.gen == gen_of(b->loop_state) && (b->loop_state & 1u)) {
            if (sink->envelope) sink->envelope(sink->ctx, e.data, e.len);
        } else {
            b->stale++;
        }
        link_alloc_release(&b->decoder.alloc, e.data, e.cap);
    }
}

static size_t ring_used(const link_ble_t *b) { return b->head - b->tail; }

// A large envelope being sent counts too: its marker has left the ring already.
size_t link_ble_tx_queued(const link_ble_t *b) { return ring_used(b) + (b->big_sending ? 1 : 0); }

static void ring_write(link_ble_t *b, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) b->ring[(b->head + i) % b->ring_size] = data[i];
    b->head += len;
}

static void ring_read(const link_ble_t *b, size_t offset, uint8_t *out, size_t len) {
    for (size_t i = 0; i < len; i++) out[i] = b->ring[(b->tail + offset + i) % b->ring_size];
}

bool link_ble_send(link_ble_t *b, const uint8_t *envelope, size_t len) {
    size_t n = link_ble_loop_up(b) && len <= LINK_BLE_MAX_ENVELOPE
                   ? link_frame_encode(envelope, len, b->scratch, sizeof(b->scratch))
                   : 0;
    if (!n || LINK_BLE_TX_HEADER + n > b->ring_size - ring_used(b)) {
        b->tx_refused++;
        return false;
    }
    const uint8_t header[LINK_BLE_TX_HEADER] = {(uint8_t)n, (uint8_t)(n >> 8)};
    ring_write(b, header, sizeof(header));
    ring_write(b, b->scratch, n);
    b->tx_frames++;
    return true;
}

bool link_ble_send_owned(link_ble_t *b, uint8_t *envelope, size_t len) {
    if (!link_ble_loop_up(b) || len > LINK_MAX_ENVELOPE || b->big_head - b->big_tail >= LINK_BLE_BIG_MAX ||
        LINK_BLE_TX_HEADER > b->ring_size - ring_used(b)) {
        b->tx_refused++;
        free(envelope);
        return false;
    }
    b->big[b->big_head % LINK_BLE_BIG_MAX].data = envelope;
    b->big[b->big_head++ % LINK_BLE_BIG_MAX].len = len;
    const uint8_t marker[LINK_BLE_TX_HEADER] = {0, 0};
    ring_write(b, marker, sizeof(marker));
    b->tx_frames++;
    return true;
}

static void big_done(link_ble_t *b) {
    free(b->big[b->big_tail % LINK_BLE_BIG_MAX].data);
    b->big[b->big_tail++ % LINK_BLE_BIG_MAX].data = NULL;
    b->big_sending = false;
}

// The large envelope at the front: pieces come from the streaming frame writer. A piece the stack cannot take now is
// made again from a copy of the writer's state.
static size_t pump_big(link_ble_t *b, size_t limit, size_t max_pieces, link_ble_piece_fn fn, void *ctx) {
    uint8_t piece[LINK_BLE_MAX_PIECE];
    size_t sent = 0;
    while (sent < max_pieces && b->big_sending) {
        if (LOAD(&b->state) != b->loop_state || !(b->loop_state & 1u)) break;
        link_frame_writer_t before = b->writer;
        size_t n = link_frame_writer_next(&b->writer, piece, limit);
        link_ble_piece_result_t r = fn(ctx, piece, n);
        if (r == LINK_BLE_PIECE_BUSY || r == LINK_BLE_PIECE_GONE) {
            b->writer = before;
            if (r == LINK_BLE_PIECE_BUSY) b->tx_busy++;
            break;
        }
        if (r == LINK_BLE_PIECE_FAILED) {
            b->tx_failed++;
            big_done(b);
            break;
        }
        b->tx_pieces++;
        sent++;
        if (link_frame_writer_done(&b->writer)) big_done(b);
    }
    return sent;
}

size_t link_ble_pump(link_ble_t *b, size_t mtu, size_t max_pieces, link_ble_piece_fn fn, void *ctx) {
    uint8_t piece[LINK_BLE_MAX_PIECE];
    size_t limit = (mtu < LINK_BLE_MIN_MTU ? LINK_BLE_MIN_MTU : mtu) - 3;
    if (limit > sizeof(piece)) limit = sizeof(piece);
    size_t sent = 0;
    for (;;) {
        if (b->big_sending) {
            sent += pump_big(b, limit, max_pieces - sent, fn, ctx);
            if (b->big_sending) break;  // busy, gone, or out of pieces for this pass
        }
        if (sent >= max_pieces || ring_used(b) == 0) break;
        // The connection changed under us: what is queued belongs to the old one (the next poll empties it).
        if (LOAD(&b->state) != b->loop_state || !(b->loop_state & 1u)) break;
        if (b->frame_left == 0) {
            uint8_t header[LINK_BLE_TX_HEADER];
            ring_read(b, 0, header, sizeof(header));
            b->tail += sizeof(header);
            b->frame_left = (size_t)header[0] | (size_t)header[1] << 8;
            if (b->frame_left == 0) {  // the marker of a large envelope: it goes now, framed on the way
                const uint8_t *data = b->big[b->big_tail % LINK_BLE_BIG_MAX].data;
                link_frame_writer_init(&b->writer, data, b->big[b->big_tail % LINK_BLE_BIG_MAX].len);
                b->big_sending = true;
                continue;
            }
        }
        size_t n = b->frame_left < limit ? b->frame_left : limit;
        ring_read(b, 0, piece, n);
        link_ble_piece_result_t r = fn(ctx, piece, n);
        if (r == LINK_BLE_PIECE_BUSY) {
            b->tx_busy++;
            break;
        }
        if (r == LINK_BLE_PIECE_GONE) break;
        if (r == LINK_BLE_PIECE_FAILED) {  // the host's decoder drops the partial frame at the next frame's 0x00
            b->tx_failed++;
            n = b->frame_left;
        } else {
            b->tx_pieces++;
            sent++;
        }
        b->tail += n;
        b->frame_left -= n;
    }
    return sent;
}

void link_ble_free(link_ble_t *b) {
    big_drop_all(b);
    while (b->inbox_tail != b->inbox_head) {
        link_ble_envelope_t *e = &b->inbox[b->inbox_tail++ % LINK_BLE_INBOX];
        link_alloc_release(&b->decoder.alloc, e->data, e->cap);
    }
    link_frame_decoder_free(&b->decoder);
}
