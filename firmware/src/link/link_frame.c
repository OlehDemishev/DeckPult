#include "link_frame.h"

#include <stdlib.h>
#include <string.h>

#define FIRST_CAPACITY 256u
// Above this the buffer goes straight to the maximum: growing 16 KB -> 32 KB -> 33 KB would need two large blocks at
// once during each realloc; this way the peak is LAST_DOUBLING + the maximum, once.
#define LAST_DOUBLING 8192u

uint32_t link_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

size_t link_frame_max_size(size_t len) {
    size_t body = len + LINK_CRC_SIZE;
    return body + body / 254 + 1 + 2;  // one code byte per 254 bytes (+1), two zero bytes
}

size_t link_frame_encode(const uint8_t *envelope, size_t len, uint8_t *out, size_t out_size) {
    if (len > LINK_MAX_ENVELOPE || out_size < link_frame_max_size(len)) return 0;
    uint32_t crc = link_crc32(envelope, len);
    const uint8_t crc_bytes[LINK_CRC_SIZE] = {(uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16),
                                              (uint8_t)(crc >> 24)};
    size_t total = len + LINK_CRC_SIZE;
    size_t o = 0;
    out[o++] = 0;
    size_t code_at = o++;  // the current block's code byte, written when the block ends
    uint8_t code = 1;
    for (size_t i = 0; i < total; i++) {
        uint8_t b = i < len ? envelope[i] : crc_bytes[i - len];
        if (b == 0) {
            out[code_at] = code;
            code_at = o++;
            code = 1;
            continue;
        }
        out[o++] = b;
        if (++code == 0xFF) {  // a full block of 254 bytes carries no implied zero
            out[code_at] = code;
            if (i + 1 == total) {  // nothing follows: no empty block at the end
                out[o++] = 0;
                return o;
            }
            code_at = o++;
            code = 1;
        }
    }
    out[code_at] = code;
    out[o++] = 0;
    return o;
}

// ---- Streaming encoder ---------------------------------------------------------------------------------------------

void link_frame_writer_init(link_frame_writer_t *w, const uint8_t *envelope, size_t len) {
    memset(w, 0, sizeof(*w));
    w->envelope = envelope;
    w->len = len;
    uint32_t crc = link_crc32(envelope, len);
    for (int i = 0; i < (int)LINK_CRC_SIZE; i++) w->crc[i] = (uint8_t)(crc >> (8 * i));
}

static uint8_t source_at(const link_frame_writer_t *w, size_t i) {
    return i < w->len ? w->envelope[i] : w->crc[i - w->len];
}

size_t link_frame_writer_next(link_frame_writer_t *w, uint8_t *out, size_t max) {
    size_t total = w->len + LINK_CRC_SIZE, o = 0;
    while (o < max && w->stage != 4) {
        switch (w->stage) {
            case 0:  // leading zero
                out[o++] = 0;
                w->stage = 1;
                break;
            case 1: {  // a block: up to 254 non-zero bytes, then (unless it is full or the end) a zero in the source
                uint8_t run = 0;
                while (run < 254 && w->pos + run < total && source_at(w, w->pos + run) != 0) run++;
                w->zero_after = run < 254 && w->pos + run < total;
                out[o++] = (uint8_t)(run + 1);
                w->left = run;
                w->stage = 2;
                break;
            }
            case 2:  // block data
                if (w->left) {
                    out[o++] = source_at(w, w->pos++);
                    w->left--;
                }
                if (w->left) break;
                if (w->zero_after) {
                    w->pos++;  // the zero this block stands for; a zero at the very end leaves an empty last block
                    w->stage = 1;
                } else {
                    w->stage = w->pos == total ? 3 : 1;
                }
                break;
            case 3:
                out[o++] = 0;
                w->stage = 4;
                break;
        }
    }
    return o;
}

bool link_frame_writer_done(const link_frame_writer_t *w) { return w->stage == 4; }

// ---- Decoder -------------------------------------------------------------------------------------------------------

static void *default_grow(void *ctx, void *p, size_t old_size, size_t new_size) {
    (void)ctx;
    (void)old_size;
    return realloc(p, new_size);
}

static void default_release(void *ctx, void *p, size_t size) {
    (void)ctx;
    (void)size;
    free(p);
}

void link_alloc_release(const link_alloc_t *a, void *p, size_t size) {
    if (!p) return;
    if (a && a->release) a->release(a->ctx, p, size);
    else free(p);
}

void link_frame_decoder_init(link_frame_decoder_t *d, const link_alloc_t *alloc, size_t max_envelope) {
    memset(d, 0, sizeof(*d));
    if (alloc) d->alloc = *alloc;
    if (!d->alloc.grow) d->alloc.grow = default_grow;
    if (!d->alloc.release) d->alloc.release = default_release;
    d->max = max_envelope + LINK_CRC_SIZE;
}

void link_frame_decoder_reset(link_frame_decoder_t *d) {
    d->len = 0;
    d->left = 0;
    d->zero_after = false;
    d->skipping = false;
    d->any = false;
}

void link_frame_decoder_free(link_frame_decoder_t *d) {
    link_alloc_release(&d->alloc, d->buf, d->cap);
    d->buf = NULL;
    d->cap = 0;
    link_frame_decoder_reset(d);
}

// Appends one decoded byte. The size limit is checked before the buffer grows, so nothing is allocated for a piece
// that is too long.
static void put(link_frame_decoder_t *d, uint8_t b) {
    if (d->skipping) return;
    if (d->len >= d->max) {
        d->skipping = true;
        d->too_long++;
        return;
    }
    if (d->len == d->cap) {
        size_t cap = !d->cap ? FIRST_CAPACITY : d->cap >= LAST_DOUBLING ? d->max : d->cap * 2;
        if (cap > d->max) cap = d->max;
        uint8_t *grown = d->alloc.grow(d->alloc.ctx, d->buf, d->cap, cap);
        if (!grown) {
            d->skipping = true;
            d->no_memory++;
            return;
        }
        d->buf = grown;
        d->cap = cap;
    }
    d->buf[d->len++] = b;
}

static void piece_end(link_frame_decoder_t *d, link_frame_cb cb, void *ctx) {
    if (!d->any || d->skipping) {
        link_frame_decoder_reset(d);
        return;
    }
    bool frame = false;
    if (d->left == 0 && d->len >= LINK_CRC_SIZE) {  // left > 0: the piece ends inside a block, not COBS
        size_t n = d->len - LINK_CRC_SIZE;
        const uint8_t *c = d->buf + n;
        uint32_t crc = (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | (uint32_t)c[3] << 24;
        frame = crc == link_crc32(d->buf, n);
        if (frame) {
            d->frames++;
            if (cb && cb(ctx, d->buf, n, d->cap)) {  // the receiver keeps the buffer
                d->buf = NULL;
                d->cap = 0;
            }
        }
    }
    if (!frame) d->text++;
    link_frame_decoder_reset(d);
}

void link_frame_decoder_feed(link_frame_decoder_t *d, const uint8_t *data, size_t n, link_frame_cb cb, void *ctx) {
    for (size_t i = 0; i < n; i++) {
        uint8_t b = data[i];
        if (b == 0) {
            piece_end(d, cb, ctx);
            continue;
        }
        if (d->left == 0) {  // code byte: the previous block's implied zero is real only if another block follows
            if (d->any && d->zero_after) put(d, 0);
            d->any = true;
            d->left = (uint8_t)(b - 1);
            d->zero_after = b != 0xFF;
        } else {
            put(d, b);
            d->left--;
        }
    }
}
