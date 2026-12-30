// One session per link (docs/LINK.md, "Session"): Hello / HelloAck, sequence numbers, Ping / Pong, the 15 s timeout,
// a protocol mismatch, and which messages are valid before HelloAck. Plain C; the link manager (link_manager.h) owns one
// session per transport and decides what happens with the messages a session lets through.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_channel.h"  // LINK_DEVICE_ID_MAX
#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_TIMEOUT_MS 15000  // nothing valid received for this long: the link is dropped
#define LINK_MAX_SEND 512      // largest envelope sent through link_send_fn (Hello, Pong, KeyEvent, Error, WifiStatus)
// Larger envelopes (LayoutPage, IconChunk, a long LayoutState) go through link_send_owned_fn, up to LINK_MAX_ENVELOPE.
#define LINK_PAGE_HEADROOM 40  // bytes in front of a page for its LayoutPage envelope's header (link_session_send_page)

// Links in priority order: the best live link is the lowest id (USB, then Bluetooth, then Wi-Fi).
// In the order of preference. Bluetooth has one link per connection: LINK_BLE + slot, slot < LINK_BLE_COUNT (D-022).
#define LINK_BLE_COUNT 3
typedef enum {
    LINK_USB = 0,
    LINK_BLE = 1,
    LINK_BLE_2,
    LINK_BLE_3,
    LINK_WIFI = LINK_BLE + LINK_BLE_COUNT,
    LINK_COUNT
} link_id_t;
static inline bool link_is_ble(link_id_t id) { return id >= LINK_BLE && id < LINK_BLE + LINK_BLE_COUNT; }

typedef enum {
    LINK_SESSION_DOWN,        // no transport
    LINK_SESSION_LISTENING,   // USB port there, no session: waits for an envelope with seq 1 from the host
    LINK_SESSION_HELLO_SENT,  // Hello sent, no HelloAck yet (rule 2: only Hello, HelloAck, Ping, Pong, Error)
    LINK_SESSION_READY,       // HelloAck with our protocol version: everything flows
    LINK_SESSION_MISMATCH,    // HelloAck with another protocol version: rule 2 and Firmware messages only
} link_session_state_t;

// What the deck says about itself in Hello. Filled once at start (board profile, MAC, version.h).
typedef struct {
    char device_id[LINK_DEVICE_ID_MAX + 1];  // "dp-" + MAC in 12 lowercase hex digits
    char board_id[48];
    char firmware_version[24];
    uint32_t width, height;
    deckpult_v0_ScreenShape shape;
    deckpult_v0_Capabilities capabilities;
    uint32_t host_slot;
} link_device_info_t;

// "dp-" + the 6 MAC bytes as 12 lowercase hex digits (out: at least 16 bytes).
void link_device_id(const uint8_t mac[6], char *out, size_t size);

// Sends encoded envelope bytes on `link` (frames them / encrypts them). False if it could not be queued: the message
// is then lost (never sent twice, never sent elsewhere).
typedef bool (*link_send_fn)(void *ctx, link_id_t link, const uint8_t *data, size_t len);
// Sends a large envelope (malloc'd, at most LINK_MAX_ENVELOPE bytes) without copying it: the transport owns `data` from
// the call on and frees it (free()) once it is sent or dropped, also when it returns false. Envelopes sent through
// either function go out in the order of the calls. False: lost, as above.
typedef bool (*link_send_owned_fn)(void *ctx, link_id_t link, uint8_t *data, size_t len);

typedef struct {
    link_id_t id;
    link_session_state_t state;
    const link_device_info_t *info;
    link_send_fn send;
    link_send_owned_fn send_owned;  // NULL: large envelopes cannot be sent
    void *send_ctx;
    uint32_t tx_seq;       // last seq sent
    uint32_t rx_seq;       // last seq received (sent back as ack)
    uint32_t last_rx_ms;   // last valid envelope
    uint32_t host_protocol;
    char host_id[40];      // HelloAck.host_id
    char host_name[64];
    bool logged_listening; // "no session" logged once per listening period
} link_session_t;

void link_session_init(link_session_t *s, link_id_t id, const link_device_info_t *info, link_send_fn send,
                       link_send_owned_fn send_owned, void *ctx);
// The transport is there. USB waits for the host; Wi-Fi (the channel is open) sends Hello at once.
void link_session_up(link_session_t *s, uint32_t now_ms);
// The transport is gone (or the link was dropped).
void link_session_down(link_session_t *s);

// Result flags of link_session_receive().
#define LINK_RX_RESTARTED 0x01  // a new session began on this link (USB: envelope with seq 1); Hello was sent
#define LINK_RX_READY 0x02      // HelloAck just made the session READY (or MISMATCH: see state)
#define LINK_RX_DELIVER 0x04    // a message for the deck (READY; on a MISMATCH only Firmware messages): the caller handles it and answers errors
#define LINK_RX_REJECTED 0x08   // not valid now; Error(UNEXPECTED_MESSAGE) was sent
#define LINK_RX_IGNORED 0x10    // no session to receive it (USB before seq 1)
uint32_t link_session_receive(link_session_t *s, const deckpult_v0_Envelope *msg, uint32_t now_ms);

// Fills seq and ack, encodes and sends one envelope. `msg` keeps its body; false if encoding or sending failed.
bool link_session_send(link_session_t *s, deckpult_v0_Envelope *msg);
bool link_session_send_error(link_session_t *s, deckpult_v0_ErrorCode code, const char *message, uint32_t in_reply_to);
// Sends LayoutPage {revision, index, page} where the encoded page is already in `buf` at LINK_PAGE_HEADROOM
// (deck_read_page). Takes `buf` (malloc'd): the envelope is built in it and handed to the transport, never copied.
bool link_session_send_page(link_session_t *s, uint32_t revision, uint32_t index, uint8_t *buf, size_t page_len);

bool link_session_active(const link_session_t *s);  // HELLO_SENT, READY or MISMATCH
bool link_session_ready(const link_session_t *s);   // READY: may carry KeyEvents and layouts
bool link_session_timed_out(const link_session_t *s, uint32_t now_ms);
const char *link_name(link_id_t id);                // "usb", "ble", "wifi" (logs, simulator)

#ifdef __cplusplus
}
#endif
