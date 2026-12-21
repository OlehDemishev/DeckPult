// Wi-Fi link to the host app (device_link.h, docs/LINK.md "Wi-Fi"): station mode only, started only when a network is
// configured. One task (wifi) does everything that may wait: joining, mDNS, connecting, the WebSocket, the handshake and
// the encryption (link_channel.c with mbedTLS). It talks to loop() through two queues: commands in (configuration,
// envelopes to send, drop), events out (status, up, down, received envelopes). LVGL and the deck core never see it.
//
// - Configuration: WifiConfig over USB (link manager) -> wifi_link_config() on the loop task -> NVS namespace
//   "dp-wifi" -> the task. Kept in plain form in NVS (docs/LINK.md). The password and the link key are never logged.
// - Joining: esp_wifi + esp_netif, credentials in RAM only (WIFI_STORAGE_RAM: NVS above is the one copy).
//   Retries and what the host is told come from wifi_logic.c (unit-tested in the simulator).
// - ESP32-C3 with Bluetooth LE: modem sleep stays on (WIFI_PS_MIN_MODEM, the IDF default, set explicitly). ESP-IDF
//   v5.5, Wi-Fi Driver guide, "Station Sleep": in coexist mode "Wi-Fi will remain active only during Wi-Fi time
//   slice, and sleep during non Wi-Fi time slice" even with WIFI_PS_NONE, so asking for no sleep gains nothing.
//   https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-guides/wifi.html
// - Finding the host: mDNS PTR query for _deckpult._tcp, the answer whose TXT id equals host_id; else the configured
//   address and port (a name ending in .local is resolved with mDNS). WebSocket client at /deck through ESP-IDF's
//   tcp_transport (esp_transport_ws, part of the pinned Arduino core): no new dependency, no HTTP server, no Origin.
// - Each binary WebSocket message is one packet. Anything malformed, too long, fragmented, a text message or a packet
//   that does not decrypt ends the connection; the task reconnects with back-off (1 s ... 30 s).
#include <Arduino.h>
#include <atomic>
#include <Preferences.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_transport.h>
#include <esp_transport_tcp.h>
#include <esp_transport_ws.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "deck/deck_alloc.h"
#include "deckpult_board.h"
#include "device_link.h"
#if DECKPULT_WIFI_MDNS
#include <mdns.h>
#endif
#include <string.h>

#include "device_link.h"
#include "link/link_channel.h"
#include "link/link_crypto.h"
#include "link/link_session.h"
#include "link/wifi_logic.h"
#include "log.h"

#if !DECKPULT_WIFI
#error "wifi_link.cpp is only for boards with capabilities.wifi (scripts/board_profile.py)"
#endif

// wifi_logic.c maps these ESP-IDF reason codes without including ESP-IDF headers.
static_assert(WIFI_REASON_NO_AP_FOUND == 201 && WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT == 15 &&
                  WIFI_REASON_HANDSHAKE_TIMEOUT == 204 && WIFI_REASON_AUTH_FAIL == 202 &&
                  WIFI_REASON_MIC_FAILURE == 14 && WIFI_REASON_BEACON_TIMEOUT == 200,
              "ESP-IDF Wi-Fi reason codes changed: update wifi_logic.c");

namespace {

constexpr const char *kNvsNamespace = "dp-wifi";
constexpr uint32_t kTaskStack = 6144;
constexpr UBaseType_t kTaskPriority = 2;  // above loop() (1)
constexpr int kConnectTimeoutMs = 5000;
constexpr int kHandshakeTimeoutMs = 5000;  // the host drops an unauthenticated connection after 5 s too
constexpr int kWriteTimeoutMs = 3000;
constexpr int kReadTimeoutMs = 3000;  // once a message has started: the rest of its header and payload
[[maybe_unused]] constexpr uint32_t kMdnsTimeoutMs = 2000;

struct Config {
    char ssid[33];
    char password[65];
    char host_id[40];
    char address[46];
    uint16_t port;
    uint8_t key[LINK_KEY_SIZE];
};

enum CmdType : uint8_t { CMD_CONFIG, CMD_SEND, CMD_DROP, EV_DISCONNECTED, EV_GOT_IP, EV_LOST_IP, EV_STOPPED };
struct Cmd {
    CmdType type;
    uint16_t reason;     // EV_DISCONNECTED
    uint32_t generation; // CMD_SEND: the connection it was meant for
    uint8_t *data;       // CMD_SEND: envelope (heap); CMD_CONFIG: Config (heap, wiped before free)
    uint32_t len;
    char ip[16];         // EV_GOT_IP
};

QueueHandle_t in_q;   // loop() and ESP-IDF events -> task
QueueHandle_t out_q;  // task -> loop()
std::atomic<uint32_t> generation{0};  // of the current connection; loop() tags what it sends with it
std::atomic<bool> link_up{false};

void wipe_free(void *p, size_t n) {
    if (!p) return;
    link_wipe(p, n);
    free(p);
}

// ---- NVS -------------------------------------------------------------------------------------------------------------
bool load_config(Config *c) {
    Preferences prefs;
    memset(c, 0, sizeof(*c));
    if (!prefs.begin(kNvsNamespace, true)) return false;  // never written yet
    bool ok = prefs.getString("ssid", c->ssid, sizeof(c->ssid)) > 0 &&
              prefs.getBytes("key", c->key, sizeof(c->key)) == sizeof(c->key);
    prefs.getString("pass", c->password, sizeof(c->password));
    prefs.getString("host", c->host_id, sizeof(c->host_id));
    prefs.getString("addr", c->address, sizeof(c->address));
    c->port = prefs.getUShort("port", 0);
    prefs.end();
    if (!ok) link_wipe(c, sizeof(*c));
    return ok;
}

bool store_config(const Config *c) {
    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) return false;
    bool ok = prefs.clear();
    if (c->ssid[0]) {
        ok = ok && prefs.putString("ssid", c->ssid) && prefs.putBytes("key", c->key, sizeof(c->key)) &&
             prefs.putString("host", c->host_id) && prefs.putUShort("port", c->port);
        if (c->password[0]) ok = ok && prefs.putString("pass", c->password);
        if (c->address[0]) ok = ok && prefs.putString("addr", c->address);
    }
    prefs.end();
    return ok;
}

// ---- Task state (only the wifi task touches these) ---------------------------------------------------------------------
Config cfg;
bool configured;
bool wifi_ready;  // esp_wifi initialised
bool radio_on;    // esp_wifi_start() done, not stopped since
[[maybe_unused]] bool mdns_ready;
wifi_logic_t logic;
deckpult_v0_WifiStatus published = deckpult_v0_WifiStatus_init_zero;
char ip_text[16];
esp_transport_handle_t tcp, ws;  // ws runs on tcp; esp_transport_destroy(ws) does not destroy tcp
link_channel_t channel;
bool handshake_done;
uint8_t seal_buf[LINK_MAX_SEND + LINK_TAG_SIZE];

void post(const wifi_link_event_t &e) {
    if (xQueueSend(out_q, &e, pdMS_TO_TICKS(100)) != pdTRUE) {
        wifi_link_event_t copy = e;
        link_rx_free(&copy.rx);  // loop() is stuck; the envelope is lost (the session times out if it stays stuck)
    }
}

void publish_status() {
    deckpult_v0_WifiStatus s = deckpult_v0_WifiStatus_init_zero;
    s.state = logic.state;
    if (configured) strlcpy(s.ssid, cfg.ssid, sizeof(s.ssid));
    if (logic.has_ip) strlcpy(s.ip, ip_text, sizeof(s.ip));
    if (memcmp(&s, &published, sizeof(s)) == 0) return;
    published = s;
    wifi_link_event_t e = {};
    e.type = WIFI_LINK_STATUS;
    e.status = s;
    post(e);
    deck_log("wifi: state %d%s%s", (int)s.state, s.ip[0] ? ", ip " : "", s.ip);
}

void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
    Cmd c = {};
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        c.type = EV_DISCONNECTED;
        c.reason = static_cast<wifi_event_sta_disconnected_t *>(data)->reason;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        c.type = EV_GOT_IP;
        esp_ip4addr_ntoa(&static_cast<ip_event_got_ip_t *>(data)->ip_info.ip, c.ip, sizeof(c.ip));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        c.type = EV_LOST_IP;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP) {
        c.type = EV_STOPPED;
    } else {
        return;
    }
    // A full queue loses an event; the back-off timer still retries (and a lost stop event ends after
    // WIFI_STOP_EVENT_MAX_MS).
    xQueueSend(in_q, &c, pdMS_TO_TICKS(100));
}

bool wifi_init() {
    if (wifi_ready) return true;
    esp_err_t err = esp_netif_init();
    if (err == ESP_OK) err = esp_event_loop_create_default();
    if (err == ESP_ERR_INVALID_STATE) err = ESP_OK;  // the event loop exists already
    if (err == ESP_OK && !esp_netif_create_default_wifi_sta()) err = ESP_FAIL;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (err == ESP_OK) err = esp_wifi_init(&init);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_event, nullptr);
    if (err == ESP_OK) err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_STOP, on_event, nullptr);
    if (err == ESP_OK) err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
    if (err != ESP_OK) {
        deck_log("ERROR: Wi-Fi init failed: %s", esp_err_to_name(err));
        return false;
    }
    wifi_ready = true;
    return true;
}

void join() {
    if (!wifi_init()) return;
    wifi_config_t wc = {};
    // The fields have no room for a terminating NUL at full length (32-byte SSID, 64-digit hex PSK): copy all of it.
    memcpy(wc.sta.ssid, cfg.ssid, strnlen(cfg.ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, cfg.password, strnlen(cfg.password, sizeof(wc.sta.password)));
    wc.sta.threshold.authmode = cfg.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    link_wipe(&wc, sizeof(wc));
    if (!radio_on) radio_on = esp_wifi_start() == ESP_OK;
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    deck_log("wifi: joining '%s'", cfg.ssid);
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) wifi_logic_disconnected(&logic, 0, millis());
}

void close_connection() {
    if (ws) {
        esp_transport_close(ws);
        esp_transport_destroy(ws);
        ws = nullptr;
    }
    if (tcp) {
        esp_transport_destroy(tcp);  // not destroyed with ws (ESP-IDF transport_ws.c)
        tcp = nullptr;
    }
    link_channel_end(&channel);
    handshake_done = false;
    if (link_up.exchange(false)) {
        wifi_link_event_t e = {};
        e.type = WIFI_LINK_DOWN;
        post(e);
    }
}

void leave() {
    close_connection();
    if (radio_on) {
        esp_wifi_disconnect();
        esp_wifi_stop();  // WIFI_EVENT_STA_STOP follows the old network's last events (one event loop, in order)
        radio_on = false;
    }
    ip_text[0] = 0;
}

// The host's address: mDNS first, then the configured one.
bool find_host(char *ip, size_t ip_size, uint16_t *port) {
#if DECKPULT_WIFI_MDNS
    if (!mdns_ready) mdns_ready = mdns_init() == ESP_OK;
    if (mdns_ready) {
        mdns_result_t *results = nullptr;
        bool found = false;
        if (mdns_query_ptr("_deckpult", "_tcp", kMdnsTimeoutMs, 8, &results) == ESP_OK) {
            for (mdns_result_t *r = results; r && !found; r = r->next) {
                bool ours = false;
                for (size_t i = 0; i < r->txt_count; i++)
                    if (!strcmp(r->txt[i].key, "id") && r->txt[i].value && !strcmp(r->txt[i].value, cfg.host_id)) ours = true;
                for (mdns_ip_addr_t *a = r->addr; ours && a && !found; a = a->next) {
                    if (a->addr.type != ESP_IPADDR_TYPE_V4) continue;
                    esp_ip4addr_ntoa(&a->addr.u_addr.ip4, ip, (int)ip_size);
                    *port = r->port;
                    found = true;
                }
            }
            mdns_query_results_free(results);
        }
        if (found) return true;
    }
#endif
    if (!cfg.address[0] || !cfg.port) return false;
    *port = cfg.port;
    size_t n = strlen(cfg.address);
#if DECKPULT_WIFI_MDNS
    if (n > 6 && !strcasecmp(cfg.address + n - 6, ".local") && mdns_ready) {
        char name[46];
        strlcpy(name, cfg.address, n - 6 + 1 < sizeof(name) ? n - 6 + 1 : sizeof(name));
        esp_ip4_addr_t a;
        if (mdns_query_a(name, kMdnsTimeoutMs, &a) != ESP_OK) return false;
        esp_ip4addr_ntoa(&a, ip, (int)ip_size);
        return true;
    }
#endif
    strlcpy(ip, cfg.address, ip_size);  // an address, or a name for DNS (esp_transport_connect resolves it)
    return true;
}

// One whole binary WebSocket message of at most `max` bytes, into a buffer from the receive budget. Waits up to
// `wait_ms` for its first byte (poll), then up to kReadTimeoutMs for the rest: esp_transport_ws forgets a frame whose
// header or payload does not arrive within one read's timeout, so reads never use a short one.
// 0 = nothing arrived (or only a control frame, answered by the transport), -1 = broken or not acceptable.
int read_message(link_rx_t *out, size_t max, int wait_ms) {
    int ready = esp_transport_poll_read(ws, wait_ms);
    if (ready < 0) return -1;
    if (ready == 0) return 0;
    char head[64];
    int n = esp_transport_read(ws, head, sizeof(head), kReadTimeoutMs);
    if (n < 0) return -1;
    ws_transport_opcodes_t op = esp_transport_ws_get_read_opcode(ws);
    if (n == 0) {
        if (op == WS_TRANSPORT_OPCODES_PING || op == WS_TRANSPORT_OPCODES_PONG) return 0;
        return -1;  // a header without payload within kReadTimeoutMs, an empty message or a close
    }
    if (op != WS_TRANSPORT_OPCODES_BINARY || !esp_transport_ws_get_fin_flag(ws)) return -1;
    int total = esp_transport_ws_get_read_payload_len(ws);
    if (total <= 0 || (size_t)total > max || n > total) return -1;
    uint8_t *buf = static_cast<uint8_t *>(link_rx_alloc.grow(link_rx_alloc.ctx, nullptr, 0, (size_t)total));
    if (!buf) {
        deck_log("wifi: no memory for a %d-byte message", total);
        return -1;
    }
    memcpy(buf, head, (size_t)n);
    int got = n;
    while (got < total) {
        int m = esp_transport_read(ws, reinterpret_cast<char *>(buf + got), total - got, kReadTimeoutMs);
        if (m <= 0) {
            link_alloc_release(&link_rx_alloc, buf, (size_t)total);
            return -1;
        }
        got += m;
    }
    *out = {buf, (uint32_t)total, (uint32_t)total};
    return 1;
}

bool write_message(const uint8_t *data, size_t len) {
    return esp_transport_ws_send_raw(ws, (ws_transport_opcodes_t)(WS_TRANSPORT_OPCODES_BINARY | WS_TRANSPORT_OPCODES_FIN),
                                     reinterpret_cast<const char *>(data), (int)len, kWriteTimeoutMs) == (int)len;
}

void connect_host() {
    char ip[46];
    uint16_t port = 0;
    if (!find_host(ip, sizeof(ip), &port)) {
        deck_log("wifi: host %s not found", cfg.host_id);
        wifi_logic_host_failed(&logic, millis());
        return;
    }
    close_connection();  // never two at once
    tcp = esp_transport_tcp_init();
    ws = tcp ? esp_transport_ws_init(tcp) : nullptr;
    if (!ws) {
        close_connection();
        wifi_logic_host_failed(&logic, millis());
        return;
    }
    esp_transport_ws_config_t wsc = {};
    wsc.ws_path = "/deck";
    wsc.propagate_control_frames = false;  // the transport answers pings itself
    esp_transport_ws_set_config(ws, &wsc);
    if (esp_transport_connect(ws, ip, port, kConnectTimeoutMs) < 0) {
        deck_log("wifi: cannot connect to %s:%u", ip, port);
        close_connection();
        wifi_logic_host_failed(&logic, millis());
        return;
    }
    // Handshake (docs/LINK.md): our hello, the host's nonce, keys.
    uint8_t mac[6];
    char device_id[LINK_DEVICE_ID_MAX + 1];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    link_device_id(mac, device_id, sizeof(device_id));
    uint8_t hello[LINK_CHANNEL_DECK_HELLO_MAX];
    size_t n = link_channel_begin(&channel, device_id, cfg.key, nullptr, hello);
    link_rx_t answer = {};
    bool ok = n && write_message(hello, n) && read_message(&answer, link_channel_max_packet(&channel, LINK_MAX_ENVELOPE), kHandshakeTimeoutMs) > 0 &&
              link_channel_host_hello(&channel, answer.data, answer.len);
    link_rx_free(&answer);
    if (!ok) {
        deck_log("wifi: handshake with %s:%u failed", ip, port);
        close_connection();
        wifi_logic_host_failed(&logic, millis());
        return;
    }
    deck_log("wifi: connected to %s:%u", ip, port);
    handshake_done = true;
    generation++;
    link_up = true;
    wifi_link_event_t e = {};
    e.type = WIFI_LINK_UP;
    post(e);
}

// Reads what the host sent; false when the connection must end.
bool receive_some() {
    for (int i = 0; i < 4; i++) {
        link_rx_t rx = {};
        int r = read_message(&rx, link_channel_max_packet(&channel, LINK_MAX_ENVELOPE), i == 0 ? 20 : 0);
        if (r == 0) return true;
        if (r < 0) return false;
        size_t len = 0;
        if (!link_channel_open(&channel, rx.data, rx.len, &len)) {
            link_rx_free(&rx);
            return false;
        }
        if (channel.authenticated && logic.state != deckpult_v0_WifiState_WIFI_STATE_CONNECTED) {
            wifi_logic_authenticated(&logic);
        }
        wifi_link_event_t e = {};
        e.type = WIFI_LINK_RX;
        e.rx = rx;
        e.rx.len = (uint32_t)len;
        post(e);
    }
    return true;
}

void apply_config(Config *c) {
    close_connection();
    if (configured) {
        bool was_on = radio_on;
        leave();
        wifi_logic_stop(&logic, was_on, millis());
    }
    link_wipe(&cfg, sizeof(cfg));
    configured = c && c->ssid[0];
    if (configured) {
        memcpy(&cfg, c, sizeof(cfg));
        if (wifi_logic_start(&logic) == WIFI_DO_JOIN) join();
    }
}

void handle(const Cmd &c) {
    switch (c.type) {
        case CMD_CONFIG:
            apply_config(reinterpret_cast<Config *>(c.data));
            wipe_free(c.data, sizeof(Config));
            break;
        case CMD_SEND: {
            bool ok = handshake_done && c.generation == generation && c.len <= LINK_MAX_ENVELOPE;
            if (ok) {
                // Small envelopes use the static buffer; a large one (LayoutPage, IconChunk) gets its own for a moment.
                uint8_t *out = c.len <= LINK_MAX_SEND ? seal_buf : static_cast<uint8_t *>(deck_big_alloc(c.len + LINK_TAG_SIZE));
                if (!out) {
                    deck_log("wifi: no memory to send %u bytes; message lost", (unsigned)c.len);
                } else {
                    ok = link_channel_seal(&channel, c.data, c.len, out) && write_message(out, c.len + LINK_TAG_SIZE);
                    if (out != seal_buf) free(out);
                    if (!ok) {
                        close_connection();
                        wifi_logic_host_failed(&logic, millis());
                    }
                }
            }
            free(c.data);
            break;
        }
        case CMD_DROP:
            if (ws) {
                close_connection();
                wifi_logic_host_failed(&logic, millis());
            }
            break;
        case EV_DISCONNECTED:
            if (logic.radio_stopping) break;  // the previous network's
            close_connection();
            if (configured) {
                deck_log("wifi: disconnected, reason %u", c.reason);
                wifi_logic_disconnected(&logic, c.reason, millis());
            }
            break;
        case EV_GOT_IP:
            if (configured && wifi_logic_got_ip(&logic) == WIFI_DO_FIND_HOST) {  // ignored for an old network
                strlcpy(ip_text, c.ip, sizeof(ip_text));
                connect_host();  // closes a connection made on the previous address
            }
            break;
        case EV_LOST_IP:
            if (configured && logic.has_ip && !logic.radio_stopping) {
                close_connection();
                wifi_logic_lost_ip(&logic, millis());
                esp_wifi_disconnect();  // join again from scratch (DHCP included)
            }
            break;
        case EV_STOPPED:
            wifi_logic_radio_stopped(&logic);
            break;
    }
}

void wifi_main(void *) {
    wifi_logic_init(&logic);
    for (;;) {
        uint32_t now = millis();
        uint32_t wait = ws ? 0 : wifi_logic_wait_ms(&logic, now);
        if (wait > 1000) wait = 1000;
        Cmd c;
        while (xQueueReceive(in_q, &c, pdMS_TO_TICKS(wait)) == pdTRUE) {
            handle(c);
            wait = 0;
        }
        if (ws && handshake_done && !receive_some()) {
            deck_log("wifi: connection closed");
            close_connection();
            wifi_logic_host_failed(&logic, millis());
        }
        switch (wifi_logic_next(&logic, millis())) {
            case WIFI_DO_JOIN: join(); break;
            case WIFI_DO_FIND_HOST: connect_host(); break;
            case WIFI_DO_LEAVE: leave(); break;
            case WIFI_DO_NOTHING: break;
        }
        publish_status();
    }
}

bool post_cmd(const Cmd &c) { return in_q && xQueueSend(in_q, &c, 0) == pdTRUE; }

}  // namespace

void wifi_link_start(void) {
    in_q = xQueueCreate(24, sizeof(Cmd));
    out_q = xQueueCreate(16, sizeof(wifi_link_event_t));
    Config *c = static_cast<Config *>(calloc(1, sizeof(Config)));
    if (c && load_config(c)) {
        deck_log("wifi: stored network '%s'", c->ssid);
        Cmd cmd = {};
        cmd.type = CMD_CONFIG;
        cmd.data = reinterpret_cast<uint8_t *>(c);
        xQueueSend(in_q, &cmd, 0);
    } else {
        free(c);
    }
    xTaskCreate(wifi_main, "wifi", kTaskStack, nullptr, kTaskPriority, nullptr);
}

bool wifi_link_config(const deckpult_v0_WifiConfig *wc, deckpult_v0_Error *error) {
    if (!wifi_config_check(wc, error)) return false;
    Config *c = static_cast<Config *>(calloc(1, sizeof(Config)));
    if (!c) {
        error->code = deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED;
        strlcpy(error->message, "out of memory", sizeof(error->message));
        return false;
    }
    strlcpy(c->ssid, wc->ssid, sizeof(c->ssid));
    strlcpy(c->password, wc->password, sizeof(c->password));
    strlcpy(c->host_id, wc->host_id, sizeof(c->host_id));
    strlcpy(c->address, wc->host_address, sizeof(c->address));
    c->port = (uint16_t)wc->port;
    if (c->ssid[0]) memcpy(c->key, wc->link_key.bytes, sizeof(c->key));
    if (!store_config(c)) {
        wipe_free(c, sizeof(*c));
        error->code = deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED;
        strlcpy(error->message, "cannot store the Wi-Fi settings", sizeof(error->message));
        return false;
    }
    if (c->ssid[0]) deck_log("wifi: network '%s' set for host %s", c->ssid, c->host_id);
    else deck_log("wifi: network forgotten");
    Cmd cmd = {};
    cmd.type = CMD_CONFIG;
    cmd.data = reinterpret_cast<uint8_t *>(c);
    if (!post_cmd(cmd)) {
        wipe_free(c, sizeof(*c));  // stored; applied at the next start
    }
    return true;
}

bool wifi_link_send(const uint8_t *envelope, size_t len) {
    if (!link_up || len > LINK_MAX_SEND) return false;
    Cmd c = {};
    c.type = CMD_SEND;
    c.generation = generation;
    c.data = static_cast<uint8_t *>(malloc(len));
    if (!c.data) return false;
    memcpy(c.data, envelope, len);
    c.len = (uint32_t)len;
    if (post_cmd(c)) return true;
    free(c.data);
    return false;
}

bool wifi_link_send_owned(uint8_t *envelope, size_t len) {
    Cmd c = {};
    c.type = CMD_SEND;
    c.generation = generation;
    c.data = envelope;
    c.len = (uint32_t)len;
    if (link_up && len <= LINK_MAX_ENVELOPE && post_cmd(c)) return true;
    free(envelope);
    return false;
}

void wifi_link_drop(void) {
    Cmd c = {};
    c.type = CMD_DROP;
    post_cmd(c);
}

bool wifi_link_next(wifi_link_event_t *out) { return out_q && xQueueReceive(out_q, out, 0) == pdTRUE; }
