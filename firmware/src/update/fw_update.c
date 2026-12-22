#include "fw_update.h"

#include <stdlib.h>
#include <string.h>

#include "deck/deck_alloc.h"
#include "hw/log.h"

#define PROBLEM(name) deckpult_v0_FirmwareProblem_FIRMWARE_PROBLEM_##name

void fw_update_init(fw_update_t *u, const fw_update_io_t *io, const char *board_id, const char *version,
                    const uint8_t (*keys)[FW_PUBLIC_KEY_SIZE], size_t key_count) {
    memset(u, 0, sizeof(*u));
    u->io = *io;
    u->board_id = board_id;
    u->version = version;
    u->keys = keys;
    u->key_count = key_count;
}

bool fw_update_possible(const fw_update_t *u) { return u->io.capacity > 0 && u->key_count > 0; }

void fw_update_stop(fw_update_t *u) {
    if (!u->active) return;
    u->active = false;
    if (u->io.abandon) u->io.abandon(u->io.ctx);
    deck_log("update: ended after %lu of %lu bytes; the running firmware stays", (unsigned long)u->written,
             (unsigned long)u->size);
}

bool fw_update_poll(fw_update_t *u, uint32_t now_ms) {
    if (!u->active) return false;
    if (u->heard) {
        u->heard = false;
        u->heard_ms = now_ms;
    }
    if (now_ms - u->heard_ms < FW_SILENCE_MS) return false;
    fw_update_stop(u);
    return true;
}

static uint32_t u32le(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// Three numbers of at most 5 digits, then the end or "-".
static bool parse_version(const char *s, uint32_t out[3]) {
    for (int i = 0; i < 3; i++) {
        int digits = 0;
        out[i] = 0;
        for (; *s >= '0' && *s <= '9'; s++, digits++) {
            if (digits == 5) return false;
            out[i] = out[i] * 10 + (uint32_t)(*s - '0');
        }
        if (!digits) return false;
        if (i < 2 && *s++ != '.') return false;
    }
    return *s == 0 || *s == '-';
}

bool fw_version_compare(const char *a, const char *b, int *result) {
    uint32_t x[3], y[3];
    if (!parse_version(a, x) || !parse_version(b, y)) return false;
    *result = 0;
    for (int i = 0; i < 3 && !*result; i++) *result = x[i] < y[i] ? -1 : x[i] > y[i];
    return true;
}

static deckpult_v0_FirmwareProblem begin(fw_update_t *u, const deckpult_v0_FirmwareBegin *msg) {
    const uint8_t *h = msg->header.bytes;
    if (msg->header.size != FW_HEADER_SIZE || memcmp(h, "DPFW", 4) != 0) return PROBLEM(BAD_HEADER);
    // The signature first: nothing else in the header means anything without it.
    bool signed_by_us = false;
    for (size_t i = 0; i < u->key_count && !signed_by_us; i++)
        signed_by_us = fw_signature_ok(u->keys[i], h, FW_SIGNED_SIZE, h + FW_SIGNED_SIZE);
    if (!signed_by_us) return PROBLEM(BAD_SIGNATURE);
    char board[49] = {0}, version[25] = {0};
    memcpy(board, h + 12, 48);
    memcpy(version, h + 60, 24);
    int order;
    if (u32le(h + 4) != FW_FORMAT || !fw_version_compare(version, u->version, &order)) return PROBLEM(BAD_HEADER);
    if (strcmp(board, u->board_id) != 0) return PROBLEM(WRONG_BOARD);
    if (order < 0) return PROBLEM(OLDER);
    uint32_t size = u32le(h + 8);
    if (size == 0) return PROBLEM(BAD_HEADER);
    if (size > u->io.capacity) return PROBLEM(TOO_LARGE);
    if (!u->io.begin(u->io.ctx, size)) return PROBLEM(FLASH);
    u->active = true;
    u->size = size;
    memcpy(u->sha256, h + 84, sizeof(u->sha256));
    deck_log("update: firmware %s, %lu bytes", version, (unsigned long)size);
    return PROBLEM(UNSPECIFIED);
}

static deckpult_v0_FirmwareProblem chunk(fw_update_t *u, const deckpult_v0_FirmwareChunk *msg) {
    size_t n = msg->data ? msg->data->size : 0;
    if (!u->active || msg->offset != u->written || n == 0 || n > FW_CHUNK_MAX || n > u->size - u->written)
        return PROBLEM(UNEXPECTED);
    if (!u->io.write(u->io.ctx, u->written, msg->data->bytes, n)) return PROBLEM(FLASH);
    u->written += (uint32_t)n;
    return PROBLEM(UNSPECIFIED);
}

// Reads the image back: the hash is that of the flash, not of what arrived.
static deckpult_v0_FirmwareProblem finish(fw_update_t *u) {
    if (!u->active || u->written != u->size) return PROBLEM(UNEXPECTED);
    uint8_t *buf = deck_big_alloc(FW_CHUNK_MAX);
    deck_sha256_t *sha = buf ? deck_sha256_new() : NULL;
    bool read = sha != NULL;
    for (uint32_t at = 0; read && at < u->size; at += FW_CHUNK_MAX) {
        size_t n = u->size - at < FW_CHUNK_MAX ? u->size - at : FW_CHUNK_MAX;
        read = u->io.read(u->io.ctx, at, buf, n);
        if (read) deck_sha256_update(sha, buf, n);
    }
    uint8_t digest[32];
    bool hashed = sha && deck_sha256_finish(sha, digest);
    free(buf);
    if (!read || !hashed) return PROBLEM(FLASH);
    if (memcmp(digest, u->sha256, sizeof(digest)) != 0) return PROBLEM(BAD_IMAGE);
    // The bootloader's own format check is part of activate().
    if (!u->io.activate(u->io.ctx)) return PROBLEM(BAD_IMAGE);
    u->active = false;
    u->restart = true;
    deck_log("update: image checked; restarting into it");
    return PROBLEM(UNSPECIFIED);
}

bool fw_update_message(fw_update_t *u, const deckpult_v0_Envelope *msg, bool allowed, deckpult_v0_FirmwareStatus *answer) {
    deckpult_v0_FirmwareProblem problem;
    bool is_begin = msg->which_body == deckpult_v0_Envelope_firmware_begin_tag;
    if (!is_begin && msg->which_body != deckpult_v0_Envelope_firmware_chunk_tag &&
        msg->which_body != deckpult_v0_Envelope_firmware_finish_tag)
        return false;
    memset(answer, 0, sizeof(*answer));
    if (!allowed || !fw_update_possible(u) || u->restart) {
        // Not the business of an update that runs on the allowed link.
        answer->state = deckpult_v0_FirmwareState_FIRMWARE_STATE_REFUSED;
        answer->problem = PROBLEM(UNEXPECTED);
        return true;
    }
    u->heard = true;
    if (is_begin) {
        fw_update_stop(u);
        u->written = 0;
        problem = begin(u, &msg->body.firmware_begin);
    } else if (msg->which_body == deckpult_v0_Envelope_firmware_chunk_tag) {
        problem = chunk(u, &msg->body.firmware_chunk);
    } else {
        problem = finish(u);
    }
    if (problem != PROBLEM(UNSPECIFIED)) {
        deck_log("update: refused (problem %d)", (int)problem);
        fw_update_stop(u);
        answer->state = deckpult_v0_FirmwareState_FIRMWARE_STATE_REFUSED;
        answer->problem = problem;
    } else {
        answer->state = u->restart ? deckpult_v0_FirmwareState_FIRMWARE_STATE_RESTARTING
                                   : deckpult_v0_FirmwareState_FIRMWARE_STATE_RECEIVING;
    }
    answer->written = u->written;
    return true;
}
