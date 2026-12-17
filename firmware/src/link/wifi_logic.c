#include "wifi_logic.h"

#include <stdio.h>
#include <string.h>

// ESP-IDF wifi_err_reason_t values (esp_wifi_types_generic.h, IDF 5.5), copied so this file builds without ESP-IDF;
// simulator/tests/wifi_logic_test.c and a static_assert in hw/wifi_link.cpp check them.
enum {
    REASON_MIC_FAILURE = 14,
    REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
    REASON_NO_AP_FOUND = 201,
    REASON_AUTH_FAIL = 202,
    REASON_HANDSHAKE_TIMEOUT = 204,
    REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210,
    REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD = 211,
    REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD = 212,
};

uint32_t wifi_backoff_next(uint32_t current_ms) {
    if (current_ms < WIFI_BACKOFF_FIRST_MS) return WIFI_BACKOFF_FIRST_MS;
    return current_ms >= WIFI_BACKOFF_MAX_MS / 2 ? WIFI_BACKOFF_MAX_MS : current_ms * 2;
}

deckpult_v0_WifiState wifi_state_for_reason(uint16_t reason) {
    switch (reason) {
        case REASON_NO_AP_FOUND:
        case REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        case REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        case REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD: return deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND;
        // WPA2: the 4-way handshake times out when the key is wrong; WPA3 (SAE): authentication fails.
        case REASON_4WAY_HANDSHAKE_TIMEOUT:
        case REASON_HANDSHAKE_TIMEOUT:
        case REASON_AUTH_FAIL:
        case REASON_MIC_FAILURE: return deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD;
        default: return deckpult_v0_WifiState_WIFI_STATE_CONNECTING;
    }
}

void wifi_logic_init(wifi_logic_t *w) {
    memset(w, 0, sizeof(*w));
    w->state = deckpult_v0_WifiState_WIFI_STATE_OFF;
}

static void schedule(wifi_logic_t *w, wifi_action_t action, uint32_t delay_ms, uint32_t now_ms) {
    w->retry_pending = true;
    w->retry_action = action;
    w->retry_at_ms = now_ms + delay_ms;
}

wifi_action_t wifi_logic_start(wifi_logic_t *w) {
    bool stopping = w->radio_stopping;
    uint32_t since = w->stopping_since_ms;
    wifi_logic_init(w);
    w->radio_stopping = stopping;  // events of the previous network may still be on their way
    w->stopping_since_ms = since;
    w->on = true;
    w->state = deckpult_v0_WifiState_WIFI_STATE_CONNECTING;
    return WIFI_DO_JOIN;
}

wifi_action_t wifi_logic_stop(wifi_logic_t *w, bool radio_was_on, uint32_t now_ms) {
    wifi_logic_init(w);
    w->radio_stopping = radio_was_on;
    w->stopping_since_ms = now_ms;
    return WIFI_DO_LEAVE;
}

void wifi_logic_radio_stopped(wifi_logic_t *w) { w->radio_stopping = false; }

void wifi_logic_disconnected(wifi_logic_t *w, uint16_t reason, uint32_t now_ms) {
    if (!w->on || w->radio_stopping) return;
    bool was_joined = w->has_ip;
    w->has_ip = false;
    deckpult_v0_WifiState state = wifi_state_for_reason(reason);
    if (state == deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD) {
        // Only while joining: a handshake failing later (rekeying) says nothing about the password.
        if (was_joined || ++w->handshake_failures < WIFI_WRONG_PASSWORD_AFTER) {
            state = deckpult_v0_WifiState_WIFI_STATE_CONNECTING;
        }
    } else {
        w->handshake_failures = 0;
    }
    w->state = state;
    w->join_backoff_ms = wifi_backoff_next(w->join_backoff_ms);
    schedule(w, WIFI_DO_JOIN, w->join_backoff_ms, now_ms);  // replaces a pending host retry
}

wifi_action_t wifi_logic_got_ip(wifi_logic_t *w) {
    if (!w->on || w->radio_stopping) return WIFI_DO_NOTHING;
    w->has_ip = true;
    w->join_backoff_ms = 0;
    w->handshake_failures = 0;
    w->host_backoff_ms = 0;
    w->retry_pending = false;
    w->state = deckpult_v0_WifiState_WIFI_STATE_SEARCHING_HOST;
    return WIFI_DO_FIND_HOST;
}

void wifi_logic_lost_ip(wifi_logic_t *w, uint32_t now_ms) {
    if (!w->on || w->radio_stopping || !w->has_ip) return;
    w->has_ip = false;
    w->state = deckpult_v0_WifiState_WIFI_STATE_CONNECTING;
    w->join_backoff_ms = wifi_backoff_next(w->join_backoff_ms);
    schedule(w, WIFI_DO_JOIN, w->join_backoff_ms, now_ms);  // replaces a pending host retry
}

void wifi_logic_host_failed(wifi_logic_t *w, uint32_t now_ms) {
    if (!w->on || !w->has_ip) return;
    w->state = deckpult_v0_WifiState_WIFI_STATE_SEARCHING_HOST;
    w->host_backoff_ms = wifi_backoff_next(w->host_backoff_ms);
    schedule(w, WIFI_DO_FIND_HOST, w->host_backoff_ms, now_ms);
}

void wifi_logic_authenticated(wifi_logic_t *w) {
    if (!w->on || !w->has_ip) return;
    w->state = deckpult_v0_WifiState_WIFI_STATE_CONNECTED;
    w->host_backoff_ms = 0;
}

wifi_action_t wifi_logic_next(wifi_logic_t *w, uint32_t now_ms) {
    if (w->radio_stopping && now_ms - w->stopping_since_ms >= WIFI_STOP_EVENT_MAX_MS) w->radio_stopping = false;
    if (!w->on || !w->retry_pending || (int32_t)(now_ms - w->retry_at_ms) < 0) return WIFI_DO_NOTHING;
    w->retry_pending = false;  // the state stays as the failure left it ("wrong password" stays visible)
    return w->retry_action;
}

uint32_t wifi_logic_wait_ms(const wifi_logic_t *w, uint32_t now_ms) {
    if (!w->on || !w->retry_pending) return UINT32_MAX;
    int32_t left = (int32_t)(w->retry_at_ms - now_ms);
    return left > 0 ? (uint32_t)left : 0;
}

static bool refuse(deckpult_v0_Error *error, const char *message) {
    error->code = deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
    snprintf(error->message, sizeof(error->message), "%s", message);
    error->in_reply_to = 0;
    return false;
}

bool wifi_config_check(const deckpult_v0_WifiConfig *c, deckpult_v0_Error *error) {
    if (!c->ssid[0]) return true;  // forget the network
    if (c->link_key.size != 32) return refuse(error, "WifiConfig: link_key must be 32 bytes");
    if (!c->host_id[0]) return refuse(error, "WifiConfig: host_id is empty");
    if (c->port == 0 || c->port > 65535) return refuse(error, "WifiConfig: port must be 1..65535");
    return true;
}
