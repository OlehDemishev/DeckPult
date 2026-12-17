// All links of the deck to host apps (docs/LINK.md): one session per transport, the best live link (USB, then Bluetooth,
// then Wi-Fi), and the deck's side effects. Plain C on the loop task; the firmware and the simulator feed it received
// envelopes and transport up / down, and it calls back for sending, the deck core and Wi-Fi set-up.
//
// - KeyEvents go out on the best READY link only, once: if that link cannot take one, it is lost, never resent
//   elsewhere (docs/LINK.md: messages are never sent twice).
// - Host messages are taken from every READY link to the active host (the host behind the best link); a link to
//   another host gets Error. Errors from the deck core answer on the link the message came from, with in_reply_to.
// - A layout upload belongs to the link its last layout message came from. When that link dies (or restarts its
//   session), the staged pages are discarded; a link dying elsewhere does not touch the upload.
// - WifiConfig is accepted over USB and Bluetooth only; WifiStatus goes to the best link after its HelloAck
//   and on every change.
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
} link_manager_io_t;

typedef struct {
    link_manager_io_t io;
    link_device_info_t info;
    link_session_t links[LINK_COUNT];
    int upload_link;  // link that carries the layout upload in progress, -1 = none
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
// The Wi-Fi state changed (ssid and ip included); sent to the best link if it differs from the last one.
void link_manager_set_wifi_status(link_manager_t *m, const deckpult_v0_WifiStatus *status);

// Best READY link, or -1.
int link_manager_best(const link_manager_t *m);
bool link_manager_ready(const link_manager_t *m, link_id_t link);
const link_session_t *link_manager_session(const link_manager_t *m, link_id_t link);

#ifdef __cplusplus
}
#endif
