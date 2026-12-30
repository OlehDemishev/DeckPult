// All links of the deck to host apps (docs/LINK.md): one session per transport, the best live link (USB, then Bluetooth,
// then Wi-Fi), and the deck's side effects. Plain C on the loop task; the firmware and the simulator feed it received
// envelopes and transport up / down, and it calls back for sending, the deck core and Wi-Fi set-up.
//
// - The active computer (D-022) is the one behind the best link: the user's choice while it is connected, else whoever has
//   the best transport; of several computers on Bluetooth the one that was active stays so. When another computer becomes active, the deck drops what the last one had sent for it alone
//   (deck_link_lost, active_changed) and the new one gets a LayoutState.
// - KeyEvents go out on the best READY link only, once: if that link cannot take one, it is lost, never resent
//   elsewhere (docs/LINK.md: messages are never sent twice).
// - Host messages are taken from every READY link to the active host (the host behind the best link); a link to
//   another host gets Error. Errors from the deck core answer on the link the message came from, with in_reply_to.
// - A layout upload belongs to the link its last layout message came from. When that link dies (or restarts its
//   session), the staged pages are discarded; a link dying elsewhere does not touch the upload.
// - A firmware update is accepted over USB only and ends with that session; each of its messages gets one FirmwareStatus.
// - WifiConfig is accepted over USB and Bluetooth only; WifiStatus goes to the best link after its HelloAck
//   and on every change.
// - LayoutState (docs/EDITOR.md) goes to the best link after its HelloAck (after WifiStatus), to the next best link when
//   the best one is lost or times out, and to the link that sent
//   a LayoutCommit that took effect or the last chunk of a stored icon, before anything else that link gets later (so
//   before the Pong of the host's next Ping, docs/LINK.md rule 7).
// - LayoutPageRequest and IconRequest are answered on the link they came from (LayoutPage of up to 33 KB, IconChunk of
//   up to 4 KB, through link_send_owned_fn: the transports frame them while they send, nothing waits).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_session.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    link_send_fn send;  // envelope bytes on a link
    // Close the transport of `link` (Wi-Fi: the connection; it reconnects by itself). USB and Bluetooth have nothing to
    // close (the Bluetooth connection belongs to the system; the host opens a new session with seq 1).
    void (*drop)(void *ctx, link_id_t link);
    // The deck core (deck_handle_host_message / deck_link_lost).
    bool (*deck_message)(void *ctx, const deckpult_v0_Envelope *msg, deckpult_v0_Error *error);
    void (*deck_link_lost)(void *ctx);
    // A WifiConfig that arrived on an allowed link: store and apply it. False with `error` filled to refuse it.
    // Never log its password or link_key.
    bool (*wifi_config)(void *ctx, const deckpult_v0_WifiConfig *config, deckpult_v0_Error *error);
    // Link states changed (status icons); may be NULL.
    void (*changed)(void *ctx);
    // Large envelopes (link_session.h). NULL: LayoutPage and IconChunk answers and long LayoutStates are lost.
    link_send_owned_fn send_owned;
    // The deck core's answers (deck_layout_state + deck_take_state_due, deck_read_page, deck_read_icon). May be NULL.
    // deck_state: `due_only` = only if a commit took effect or an icon was stored since the last call; false = nothing
    // to send. The state's missing_icons are released by the caller (pb_release).
    bool (*deck_state)(void *ctx, bool due_only, deckpult_v0_LayoutState *out);
    bool (*deck_read_page)(void *ctx, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf,
                           size_t *len, deckpult_v0_Error *error);
    bool (*deck_read_icon)(void *ctx, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                           uint32_t *total, deckpult_v0_Error *error);
    // FirmwareBegin, FirmwareChunk, FirmwareFinish (update/fw_update.h). Fills the answer; `allowed` = it came over USB.
    // NULL: this build takes no updates.
    void (*firmware)(void *ctx, const deckpult_v0_Envelope *msg, bool allowed, deckpult_v0_FirmwareStatus *answer);
    // The USB session ended: an update in progress is over. May be NULL.
    void (*firmware_link_lost)(void *ctx);
    // Another computer than the last one is active now. May be NULL.
    void (*active_changed)(void *ctx);
} link_manager_io_t;

typedef struct {
    char id[40];    // HelloAck.host_id
    char name[64];
    bool active;
} link_host_t;

typedef struct {
    link_manager_io_t io;
    link_device_info_t info;
    link_session_t links[LINK_COUNT];
    int upload_link;  // link that carries the layout or icon upload in progress, -1 = none
    int state_link;   // best link that was last sent a LayoutState, -1 = none
    char chosen[40];  // host_id the user chose; empty = whoever has the best transport
    char active[40];  // host_id of the last active computer
    bool wifi_capable;
    deckpult_v0_WifiStatus wifi_status;
    uint32_t key_events_lost;  // no READY link, or the link refused it
} link_manager_t;

void link_manager_init(link_manager_t *m, const link_device_info_t *info, const link_manager_io_t *io);
void link_manager_up(link_manager_t *m, link_id_t link, uint32_t now_ms);
void link_manager_down(link_manager_t *m, link_id_t link);
// One received envelope (encoded); `data` stays the caller's.
void link_manager_receive(link_manager_t *m, link_id_t link, const uint8_t *data, size_t len, uint32_t now_ms);
// Timeouts. Call often (every loop).
void link_manager_poll(link_manager_t *m, uint32_t now_ms);

// deck_sinks_t.send_key_event: false if no link took it (nothing is connected, or the link's queue is full).
bool link_manager_send_key_event(link_manager_t *m, const deckpult_v0_KeyEvent *event);
// deck_sinks_t.send_encoder_event: false if no link took it.
bool link_manager_send_encoder_event(link_manager_t *m, const deckpult_v0_EncoderEvent *event);
// deck_sinks_t.send_question_answer: false if no link took it.
bool link_manager_send_question_answer(link_manager_t *m, const deckpult_v0_QuestionAnswer *answer);
// The Wi-Fi state changed (ssid and ip included); sent to the best link if it differs from the last one.
void link_manager_set_wifi_status(link_manager_t *m, const deckpult_v0_WifiStatus *status);

// The computers with a READY link, each once, in the order of their links. Returns their number (at most LINK_COUNT).
int link_manager_hosts(const link_manager_t *m, link_host_t out[LINK_COUNT]);
// The user's choice; NULL or empty = none. A computer that is not connected takes over as soon as it is.
void link_manager_choose(link_manager_t *m, const char *host_id);
// Whether keyboard reports may go out on `link` (USB or Bluetooth): not if that link leads to another computer than the
// active one. A link without a session (a computer without the app) is allowed only while no choice is in effect, and a
// Bluetooth one only while the active computer has no Bluetooth link itself (it is then certainly another computer).
bool link_manager_hid_allowed(const link_manager_t *m, link_id_t link);

// Best READY link to the active computer, or -1.
int link_manager_best(const link_manager_t *m);
bool link_manager_ready(const link_manager_t *m, link_id_t link);
const link_session_t *link_manager_session(const link_manager_t *m, link_id_t link);

#ifdef __cplusplus
}
#endif
