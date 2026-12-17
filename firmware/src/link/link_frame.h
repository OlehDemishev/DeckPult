// USB frames (docs/LINK.md, "USB"): 0x00 COBS(envelope bytes + CRC-32 little-endian) 0x00. Plain C, no allocation on
// the encode side; the decoder is streaming, survives garbage and log text, and never holds more than the size limit.
// Used by the firmware (USB task) and the simulator (fake link, --pty).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_MAX_ENVELOPE 33024u  // docs/LINK.md rule 5: longer envelopes are dropped
#define LINK_CRC_SIZE 4u

uint32_t link_crc32(const uint8_t *data, size_t len);  // IEEE (zlib)

// Bytes a frame for an envelope of `len` bytes needs at most: both zero bytes, COBS overhead and the CRC.
size_t link_frame_max_size(size_t len);
// Writes the whole frame (leading and trailing 0x00) into `out`. Returns its length, or 0 if `out` is too small or the
// envelope is longer than LINK_MAX_ENVELOPE.
size_t link_frame_encode(const uint8_t *envelope, size_t len, uint8_t *out, size_t out_size);

// Memory for the decoder's buffer. The firmware passes one that counts bytes against a shared receive budget (and uses
// PSRAM where there is some); NULL fields mean malloc / realloc / free.
typedef struct {
    void *ctx;
    // Grows `p` (NULL = new) from `old_size` to `new_size` bytes; NULL on failure (then `p` is unchanged).
    void *(*grow)(void *ctx, void *p, size_t old_size, size_t new_size);
    void (*release)(void *ctx, void *p, size_t size);
} link_alloc_t;

// A complete, CRC-checked envelope. `data` holds `len` envelope bytes in a buffer of `capacity` bytes made by the
// decoder's allocator. Return true to keep the buffer (free it later with link_alloc_release(alloc, data, capacity)),
// false to let the decoder reuse it.
typedef bool (*link_frame_cb)(void *ctx, uint8_t *data, size_t len, size_t capacity);

typedef struct {
    link_alloc_t alloc;
    size_t max;        // largest decoded piece kept: max envelope + CRC
    uint8_t *buf;      // decoded bytes of the current piece
    size_t len, cap;
    uint8_t left;      // bytes left in the current COBS block (0 = next byte is a code byte)
    bool zero_after;   // the current block ends with an implied zero (code < 0xFF)
    bool skipping;     // too long or out of memory: ignore everything up to the next 0x00
    bool any;          // the current piece has at least one byte
    // Counters, for logs and tests.
    uint32_t frames;   // envelopes handed out
    uint32_t text;     // non-empty pieces that were not frames (log text, garbage, bad CRC)
    uint32_t too_long; // pieces dropped for the size limit
    uint32_t no_memory;
} link_frame_decoder_t;

// `alloc` may be NULL (malloc). `max_envelope` is usually LINK_MAX_ENVELOPE.
void link_frame_decoder_init(link_frame_decoder_t *d, const link_alloc_t *alloc, size_t max_envelope);
// Forgets a half-received piece (the next byte starts a new piece); keeps the buffer.
void link_frame_decoder_reset(link_frame_decoder_t *d);
void link_frame_decoder_free(link_frame_decoder_t *d);
// Feeds received bytes; calls `cb` once per complete envelope, in order.
void link_frame_decoder_feed(link_frame_decoder_t *d, const uint8_t *data, size_t n, link_frame_cb cb, void *ctx);

void link_alloc_release(const link_alloc_t *a, void *p, size_t size);

#ifdef __cplusplus
}
#endif
