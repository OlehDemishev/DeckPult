// Receiving a firmware update (docs/FIRMWARE-UPDATE.md, D-053): checks the signed header before anything is erased, writes the
// image to the slot that is not running, checks what is really in flash, and only then makes that slot the next to start.
// Plain C on the loop task; the flash is behind fw_update_io_t (fw_slot.cpp on the device, memory in the tests).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "deck/deck_sha256.h"
#include "fw_signature.h"
#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

// Update file = header, then the image. Header, integers little-endian, texts padded with zeros:
//   0 "DPFW"   4 format (1)   8 image size   12 board id [48]   60 firmware version [24]   84 SHA-256 of the image [32]
//   116 zeros [12]   128 signature [64] over bytes 0..127
#define FW_HEADER_SIZE 192
#define FW_SIGNED_SIZE 128
#define FW_FORMAT 1
#define FW_CHUNK_MAX 4096
#define FW_SILENCE_MS 30000  // without a Firmware message an update is over; longer than the app waits for an answer

typedef struct {
    void *ctx;
    uint32_t capacity;                          // bytes in the slot that is not running; 0 = updates are not possible
    bool (*begin)(void *ctx, uint32_t size);    // prepare that slot; also after an update that was not finished
    bool (*write)(void *ctx, uint32_t offset, const uint8_t *data, size_t len);  // in order, without gaps
    bool (*read)(void *ctx, uint32_t offset, uint8_t *out, size_t len);
    bool (*activate)(void *ctx);                // start from that slot next time
    void (*abandon)(void *ctx);                 // the update ended without activate()
} fw_update_io_t;

typedef struct {
    fw_update_io_t io;
    const char *board_id;
    const char *version;                              // of the running firmware
    const uint8_t (*keys)[FW_PUBLIC_KEY_SIZE];        // any of them may have signed
    size_t key_count;
    bool active;     // between a good FirmwareBegin and the end
    bool restart;    // the new image is in place: send the answer, then restart
    bool heard;      // a message came since the last fw_update_poll()
    uint32_t heard_ms;
    uint32_t size;
    uint32_t written;
    uint8_t sha256[32];
} fw_update_t;

void fw_update_init(fw_update_t *u, const fw_update_io_t *io, const char *board_id, const char *version,
                    const uint8_t (*keys)[FW_PUBLIC_KEY_SIZE], size_t key_count);
bool fw_update_possible(const fw_update_t *u);

// Handles FirmwareBegin, FirmwareChunk or FirmwareFinish and fills the answer. False: `msg` is none of them.
// `allowed`: the message came over a link that may update (USB).
bool fw_update_message(fw_update_t *u, const deckpult_v0_Envelope *msg, bool allowed, deckpult_v0_FirmwareStatus *answer);
// Every loop. True if an update just ended because the app fell silent.
bool fw_update_poll(fw_update_t *u, uint32_t now_ms);
// The link that carried the update is gone.
void fw_update_stop(fw_update_t *u);

// "1.2.3" or "1.2.3-anything" (compared without the suffix): <0, 0, >0 like strcmp. False if one of them is malformed.
bool fw_version_compare(const char *a, const char *b, int *result);

#ifdef __cplusplus
}
#endif
