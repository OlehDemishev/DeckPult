// Wi-Fi task decisions (firmware/src/link/wifi_logic.c): back-off 1 s ... 30 s, wrong password told apart from
// network not found (and from one flaky handshake), host search retries, and the WifiConfig checks.
#include "link/wifi_logic.h"

#include "link_test_util.h"

namespace {

void backoff() {
    uint32_t want[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000};
    uint32_t d = 0;
    for (uint32_t w : want) {
        d = wifi_backoff_next(d);
        CHECK_EQ(d, w);
    }
}

void reasons() {
    // ESP-IDF 5.5 wifi_err_reason_t values (esp_wifi_types_generic.h).
    CHECK_EQ((int)wifi_state_for_reason(201), (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);  // NO_AP_FOUND
    CHECK_EQ((int)wifi_state_for_reason(210), (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);
    CHECK_EQ((int)wifi_state_for_reason(211), (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);
    CHECK_EQ((int)wifi_state_for_reason(15), (int)deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD);  // 4-way timeout
    CHECK_EQ((int)wifi_state_for_reason(204), (int)deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD);
    CHECK_EQ((int)wifi_state_for_reason(202), (int)deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD);  // SAE (WPA3)
    CHECK_EQ((int)wifi_state_for_reason(200), (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);  // beacon timeout
    CHECK_EQ((int)wifi_state_for_reason(8), (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);
}

void joining() {
    wifi_logic_t w;
    wifi_logic_init(&w);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_OFF);
    CHECK_EQ(wifi_logic_next(&w, 0), WIFI_DO_NOTHING);  // not configured: nothing ever happens
    CHECK_EQ(wifi_logic_start(&w), WIFI_DO_JOIN);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);

    // Network not found: shown at once, retried with back-off.
    uint32_t now = 0;
    wifi_logic_disconnected(&w, 201, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 1000u);
    CHECK_EQ(wifi_logic_next(&w, now + 999), WIFI_DO_NOTHING);
    CHECK_EQ(wifi_logic_next(&w, now + 1000), WIFI_DO_JOIN);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);  // stays visible while retrying
    now += 1000;
    wifi_logic_disconnected(&w, 201, now);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 2000u);

    // One failed handshake is not yet "wrong password"; two in a row are.
    now += 2000;
    CHECK_EQ(wifi_logic_next(&w, now), WIFI_DO_JOIN);
    wifi_logic_disconnected(&w, 15, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);
    now += 4000;
    CHECK_EQ(wifi_logic_next(&w, now), WIFI_DO_JOIN);
    wifi_logic_disconnected(&w, 15, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD);
    // Back-off keeps growing up to 30 s.
    for (int i = 0; i < 10; i++) {
        now += wifi_logic_wait_ms(&w, now);
        CHECK_EQ(wifi_logic_next(&w, now), WIFI_DO_JOIN);
        wifi_logic_disconnected(&w, 15, now);
    }
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 30000u);

    // Joined: back-off reset, look for the host.
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_FIND_HOST);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_SEARCHING_HOST);
    CHECK_EQ(wifi_logic_next(&w, now + 100000), WIFI_DO_NOTHING);  // the old join retry is gone

    // Host not reachable: retries back off too.
    wifi_logic_host_failed(&w, now);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 1000u);
    now += 1000;
    CHECK_EQ(wifi_logic_next(&w, now), WIFI_DO_FIND_HOST);
    wifi_logic_host_failed(&w, now);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 2000u);
    now += 2000;
    CHECK_EQ(wifi_logic_next(&w, now), WIFI_DO_FIND_HOST);
    wifi_logic_authenticated(&w);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTED);
    // The connection closes: search again after 1 s (back-off was reset by the success).
    wifi_logic_host_failed(&w, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_SEARCHING_HOST);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 1000u);

    // A handshake timeout after being joined (rekeying) never says "wrong password".
    wifi_logic_got_ip(&w);
    wifi_logic_disconnected(&w, 15, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);
    wifi_logic_got_ip(&w);
    wifi_logic_disconnected(&w, 15, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);

    // Forgotten: off, and nothing more is scheduled.
    CHECK_EQ(wifi_logic_stop(&w, true, now), WIFI_DO_LEAVE);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_OFF);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), UINT32_MAX);
    wifi_logic_disconnected(&w, 201, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_OFF);
}

void lost_ip() {
    wifi_logic_t w;
    wifi_logic_init(&w);
    wifi_logic_start(&w);
    uint32_t now = 1000;
    wifi_logic_got_ip(&w);
    wifi_logic_authenticated(&w);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTED);
    wifi_logic_host_failed(&w, now);  // a pending host retry ...
    wifi_logic_authenticated(&w);
    wifi_logic_lost_ip(&w, now);      // ... is replaced by joining again
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);
    CHECK(!w.has_ip);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), 1000u);
    CHECK_EQ(wifi_logic_next(&w, now + 1000), WIFI_DO_JOIN);
    wifi_logic_lost_ip(&w, now);  // no address: nothing to lose, nothing scheduled
    CHECK_EQ(wifi_logic_wait_ms(&w, now), UINT32_MAX);
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_FIND_HOST);
}

// Replacing the network: the old network's late events (our own esp_wifi_disconnect(), a DHCP answer) must not count
// against the new one, until the radio's stop event or WIFI_STOP_EVENT_MAX_MS.
void stale_events() {
    wifi_logic_t w;
    wifi_logic_init(&w);
    wifi_logic_start(&w);
    uint32_t now = 5000;
    wifi_logic_got_ip(&w);
    wifi_logic_stop(&w, true, now);
    CHECK_EQ(wifi_logic_start(&w), WIFI_DO_JOIN);  // new network
    wifi_logic_disconnected(&w, 15, now);  // old: our own disconnect
    wifi_logic_disconnected(&w, 15, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_CONNECTING);
    CHECK_EQ(w.handshake_failures, 0);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), UINT32_MAX);
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_NOTHING);  // a late address of the old network
    CHECK(!w.has_ip);
    wifi_logic_lost_ip(&w, now);
    CHECK_EQ(wifi_logic_wait_ms(&w, now), UINT32_MAX);
    wifi_logic_radio_stopped(&w);  // WIFI_EVENT_STA_STOP: from now on events are the new network's
    wifi_logic_disconnected(&w, 201, now);
    CHECK_EQ((int)w.state, (int)deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND);

    // A lost stop event ends after WIFI_STOP_EVENT_MAX_MS.
    wifi_logic_stop(&w, true, now);
    wifi_logic_start(&w);
    wifi_logic_next(&w, now + WIFI_STOP_EVENT_MAX_MS - 1);
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_NOTHING);
    wifi_logic_next(&w, now + WIFI_STOP_EVENT_MAX_MS);
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_FIND_HOST);

    // The radio was never started (init failed): nothing to wait for.
    wifi_logic_stop(&w, false, now);
    wifi_logic_start(&w);
    CHECK_EQ(wifi_logic_got_ip(&w), WIFI_DO_FIND_HOST);
}

void config_check() {
    deckpult_v0_WifiConfig c = deckpult_v0_WifiConfig_init_zero;
    deckpult_v0_Error e = deckpult_v0_Error_init_zero;
    CHECK(wifi_config_check(&c, &e));  // empty ssid: forget
    std::snprintf(c.ssid, sizeof(c.ssid), "Net");
    std::snprintf(c.host_id, sizeof(c.host_id), "h");
    c.port = 5000;
    c.link_key.size = 31;
    CHECK(!wifi_config_check(&c, &e));
    CHECK_EQ((int)e.code, (int)deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE);
    c.link_key.size = 32;
    CHECK(wifi_config_check(&c, &e));
    c.port = 0;
    CHECK(!wifi_config_check(&c, &e));
    c.port = 70000;
    CHECK(!wifi_config_check(&c, &e));
    c.port = 1;
    c.host_id[0] = 0;
    CHECK(!wifi_config_check(&c, &e));
}

}  // namespace

int main() {
    backoff();
    reasons();
    joining();
    lost_ip();
    stale_events();
    config_check();
    return test_summary("wifi_logic");
}
