// What the Wi-Fi task does next, as plain C (unit-tested in simulator/tests): join the network, find the host (mDNS,
// then the fallback address), connect, and back off between attempts (1 s, 2 s, 4 s ... 30 s, docs/LINK.md). Also turns
// ESP-IDF disconnect reasons into the WifiState the host is told, and checks a WifiConfig.
//
// The ESP-IDF calls themselves (esp_wifi, mDNS, WebSocket) are in hw/wifi_link.cpp; it feeds the results in here.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_BACKOFF_FIRST_MS 1000
#define WIFI_BACKOFF_MAX_MS 30000
// A wrong password looks like a handshake that fails; so does a weak signal now and then. Only this many failed
// handshakes in a row count as "wrong password".
#define WIFI_WRONG_PASSWORD_AFTER 2
// After stopping the radio, events of the old network (disconnected, got IP) are ignored until ESP-IDF reports the
// stop (WIFI_EVENT_STA_STOP), or at most this long.
#define WIFI_STOP_EVENT_MAX_MS 3000

typedef enum {
    WIFI_DO_NOTHING,       // wait for an event (or wifi_logic_next's time)
    WIFI_DO_JOIN,          // esp_wifi_connect()
    WIFI_DO_FIND_HOST,     // mDNS query for the host_id, else the fallback address
    WIFI_DO_LEAVE,         // stop Wi-Fi
} wifi_action_t;

typedef struct {
    deckpult_v0_WifiState state;
    bool on;             // configured and started
    bool has_ip;
    uint32_t join_backoff_ms, host_backoff_ms;
    bool retry_pending;
    wifi_action_t retry_action;
    uint32_t retry_at_ms;
    uint8_t handshake_failures;
    bool radio_stopping;  // stopped for a new or no network; the old network's events are still arriving
    uint32_t stopping_since_ms;
} wifi_logic_t;

void wifi_logic_init(wifi_logic_t *w);  // OFF
wifi_action_t wifi_logic_start(wifi_logic_t *w);  // a network is configured: CONNECTING, join
// Forgotten or replaced: OFF, leave. `radio_was_on`: the radio was started, so its stop event will follow; until then
// (or WIFI_STOP_EVENT_MAX_MS) disconnect and IP events belong to the old network and are ignored.
wifi_action_t wifi_logic_stop(wifi_logic_t *w, bool radio_was_on, uint32_t now_ms);
void wifi_logic_radio_stopped(wifi_logic_t *w);  // WIFI_EVENT_STA_STOP arrived
// The station lost (or never got) the network; `reason` is ESP-IDF's wifi_err_reason_t. Schedules the next join.
void wifi_logic_disconnected(wifi_logic_t *w, uint16_t reason, uint32_t now_ms);
wifi_action_t wifi_logic_got_ip(wifi_logic_t *w);  // SEARCHING_HOST, find the host now
// The station lost its address (DHCP lease, IP_EVENT_STA_LOST_IP): CONNECTING, join again after the back-off.
void wifi_logic_lost_ip(wifi_logic_t *w, uint32_t now_ms);
// The host could not be reached (not found, connection refused, handshake failed, closed): retry later.
void wifi_logic_host_failed(wifi_logic_t *w, uint32_t now_ms);
// The first packet from the host decrypted: CONNECTED.
void wifi_logic_authenticated(wifi_logic_t *w);
// Called when nothing else happens: the scheduled retry if it is due.
wifi_action_t wifi_logic_next(wifi_logic_t *w, uint32_t now_ms);
// Milliseconds until the next scheduled retry (UINT32_MAX = none): how long the task may sleep.
uint32_t wifi_logic_wait_ms(const wifi_logic_t *w, uint32_t now_ms);

// What the host is told for a disconnect reason before / while joined.
deckpult_v0_WifiState wifi_state_for_reason(uint16_t reason);
uint32_t wifi_backoff_next(uint32_t current_ms);  // 0 -> 1000 -> 2000 ... -> 30000

// A WifiConfig from the host. False with `error` (code + message, no secrets) if it cannot be used.
bool wifi_config_check(const deckpult_v0_WifiConfig *config, deckpult_v0_Error *error);

#ifdef __cplusplus
}
#endif
