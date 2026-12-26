#include "sim_link.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <termios.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>  // openpty
#else
#include <pty.h>
#endif

#include "json_proto.h"
#include "link/link_ble.h"
#include "link/link_frame.h"
#include "link/link_manager.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "ui/computers.h"
#include "ui/link_ui.h"
#include "version.h"

using nlohmann::json;

namespace {

struct State {
    bool ready = false;
    deck_t *deck = nullptr;
    link_manager_t m;
    link_frame_decoder_t deck_rx;  // the deck's decoder for bytes from the host (fake port or pty)
    link_frame_decoder_t host_rx;  // a host app's decoder for what the deck wrote on the fake port
    uint32_t frames_written = 0;   // frames the deck wrote on the fake port
    // Bluetooth: the firmware's link_ble.c, with the BLE task's calls made in place and the "stack" below.
    // One per connection, as in ble_hid.c.
    struct Ble {
        link_ble_t link;
        uint8_t ring[4096];
        link_frame_decoder_t host_rx;  // the host app's decoder for TX notifications
    } ble[LINK_BLE_COUNT];
    size_t ble_mtu = 185;              // ATT MTU (macOS usually negotiates 185)
    int ble_budget = -1;               // TX pieces the stack still takes; -1 = any
    uint32_t host_seq[LINK_COUNT] = {};
    uint32_t now = 0;
    std::vector<std::string> sent;
    std::vector<std::vector<uint8_t>> received[LINK_COUNT];  // envelopes the host got, since the last clear
    int pty = -1, pty_slave = -1;
    std::string pty_out;  // not yet written to the pty
} s;

constexpr size_t kPtyBacklog = 256 * 1024;  // beyond this nobody reads: drop, never block

void pty_write(const uint8_t *data, size_t len) {
    if (s.pty < 0) return;
    if (s.pty_out.size() + len > kPtyBacklog) return;  // whole units only: a frame or a log line
    if (len) s.pty_out.append(reinterpret_cast<const char *>(data), len);
    while (!s.pty_out.empty()) {
        ssize_t n = write(s.pty, s.pty_out.data(), s.pty_out.size());
        if (n <= 0) break;  // EAGAIN: the app is not reading right now
        s.pty_out.erase(0, (size_t)n);
    }
}

// What a host app received on `link`: a summary line for scripts, the bytes for read-back checks.
void host_got(link_id_t link, const uint8_t *data, size_t len) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    pb_istream_t is = pb_istream_from_buffer(data, len);
    if (pb_decode(&is, deckpult_v0_Envelope_fields, &e)) {
        s.sent.push_back(std::string(link_name(link)) + " " + envelope_summary(e));
        s.received[link].emplace_back(data, data + len);
    }
    pb_release(deckpult_v0_Envelope_fields, &e);
}

bool host_frame(void *, uint8_t *data, size_t len, size_t) {
    host_got(LINK_USB, data, len);
    return false;
}

// The port: frames and log lines, each written whole.
void usb_port_write(const uint8_t *data, size_t len) {
    if (s.pty >= 0) pty_write(data, len);
    else link_frame_decoder_feed(&s.host_rx, data, len, host_frame, nullptr);
}

// `ctx` of the Bluetooth callbacks is the link.
link_id_t link_of(void *ctx) { return (link_id_t)(intptr_t)ctx; }
void *ctx_of(link_id_t link) { return (void *)(intptr_t)link; }
State::Ble &ble_of(link_id_t link) { return s.ble[link - LINK_BLE]; }

bool ble_host_frame(void *ctx, uint8_t *data, size_t len, size_t) {
    host_got(link_of(ctx), data, len);
    return false;
}

link_ble_piece_result_t ble_notify(void *ctx, const uint8_t *piece, size_t len) {
    if (s.ble_budget == 0) return LINK_BLE_PIECE_BUSY;  // "no buffer": the deck retries later
    if (s.ble_budget > 0) s.ble_budget--;
    link_frame_decoder_feed(&ble_of(link_of(ctx)).host_rx, piece, len, ble_host_frame, ctx);
    return LINK_BLE_PIECE_SENT;
}

void ble_transport(void *ctx, bool up) {
    link_id_t link = link_of(ctx);
    if (up) {
        link_frame_decoder_reset(&ble_of(link).host_rx);  // a new subscription: the app starts a fresh stream
        link_manager_up(&s.m, link, s.now);
    } else {
        link_manager_down(&s.m, link);
    }
}

void ble_envelope(void *ctx, const uint8_t *data, size_t len) { link_manager_receive(&s.m, link_of(ctx), data, len, s.now); }

// main.cpp links_loop() + ble_link_pump(), in one step.
void ble_loop() {
    for (int i = LINK_BLE; i < LINK_BLE + LINK_BLE_COUNT; i++) {
        void *ctx = ctx_of((link_id_t)i);
        const link_ble_sink_t sink = {ctx, ble_transport, ble_envelope};
        link_ble_poll(&ble_of((link_id_t)i).link, 8, &sink);
    }
    for (int i = LINK_BLE; i < LINK_BLE + LINK_BLE_COUNT; i++)
        link_ble_pump(&ble_of((link_id_t)i).link, s.ble_mtu, 4, ble_notify, ctx_of((link_id_t)i));
}

bool io_send(void *, link_id_t link, const uint8_t *data, size_t len) {
    if (link_is_ble(link)) return link_ble_send(&ble_of(link).link, data, len);
    if (link == LINK_USB) {
        std::vector<uint8_t> frame(link_frame_max_size(len));
        size_t n = link_frame_encode(data, len, frame.data(), frame.size());
        if (!n) return false;
        s.frames_written++;
        usb_port_write(frame.data(), n);
        std::printf("link usb out %zu bytes\n", len);
        return true;
    }
    host_got(link, data, len);
    return true;
}

// Large envelopes: USB through the streaming frame writer in small pieces, as the device's USB task sends them;
// Bluetooth through link_ble.c; Wi-Fi as one packet.
bool io_send_owned(void *, link_id_t link, uint8_t *data, size_t len) {
    if (link_is_ble(link)) return link_ble_send_owned(&ble_of(link).link, data, len);
    if (link == LINK_USB) {
        link_frame_writer_t w;
        link_frame_writer_init(&w, data, len);
        std::vector<uint8_t> frame;
        uint8_t piece[64];
        while (size_t n = link_frame_writer_next(&w, piece, sizeof(piece))) frame.insert(frame.end(), piece, piece + n);
        s.frames_written++;
        usb_port_write(frame.data(), frame.size());  // one unit: never interleaved with a log line
        std::printf("link usb out %zu bytes\n", len);
    } else {
        host_got(link, data, len);
    }
    std::free(data);
    return true;
}

bool io_deck_state(void *, bool due_only, deckpult_v0_LayoutState *out) {
    if (due_only && !deck_take_state_due(s.deck)) return false;
    return deck_layout_state(s.deck, out);
}

bool io_deck_read_page(void *, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf, size_t *len,
                       deckpult_v0_Error *error) {
    return deck_read_page(s.deck, req, headroom, buf, len, error);
}

bool io_deck_read_icon(void *, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                       uint32_t *total, deckpult_v0_Error *error) {
    return deck_read_icon(s.deck, req, out, max, n, total, error);
}

void io_changed(void *) {
    link_ui_set_usb_data(link_manager_ready(&s.m, LINK_USB));
    if (link_manager_best(&s.m) < 0) deck_question_drop(s.deck);
    computers_changed();
}

void io_active_changed(void *) { deck_question_drop(s.deck); }
void save_computer(const char *host_id) { std::printf("computer chosen: %s\n", host_id); }

void io_drop(void *, link_id_t link) { std::printf("link %s: transport closed by the deck\n", link_name(link)); }

bool io_deck_message(void *, const deckpult_v0_Envelope *msg, deckpult_v0_Error *error) {
    return deck_handle_host_message(s.deck, msg, error);
}

void io_deck_link_lost(void *) { deck_link_lost(s.deck); }

bool io_wifi_config(void *, const deckpult_v0_WifiConfig *c, deckpult_v0_Error *error) {
    if (c->link_key.size != 32 && c->ssid[0]) {
        error->code = deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
        std::snprintf(error->message, sizeof(error->message), "WifiConfig: link_key must be 32 bytes");
        return false;
    }
    // The simulator has no Wi-Fi: the configuration is only reported (never the password or the key).
    std::printf("wifi config: network '%s', host %s\n", c->ssid, c->host_id);
    return true;
}

bool deck_frame(void *, uint8_t *data, size_t len, size_t) {
    link_manager_receive(&s.m, LINK_USB, data, len, s.now);
    return false;
}

}  // namespace

void sim_link_init(deck_t *deck, const char *board_id, uint32_t width, uint32_t height, bool round,
                   const deckpult_v0_Capabilities &caps) {
    s.deck = deck;
    link_device_info_t info = {};
    const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x51, 0x4d};  // a locally administered address: "the simulator"
    link_device_id(mac, info.device_id, sizeof(info.device_id));
    std::snprintf(info.board_id, sizeof(info.board_id), "%s", board_id);
    std::snprintf(info.firmware_version, sizeof(info.firmware_version), "%s", DECKPULT_FIRMWARE_VERSION);
    info.width = width;
    info.height = height;
    info.shape = round ? deckpult_v0_ScreenShape_SCREEN_SHAPE_ROUND : deckpult_v0_ScreenShape_SCREEN_SHAPE_RECT;
    info.capabilities = caps;
    link_manager_io_t io = {nullptr,       io_send,          io_drop,          io_deck_message,
                            io_deck_link_lost, io_wifi_config, io_changed,     io_send_owned,
                            io_deck_state, io_deck_read_page, io_deck_read_icon, nullptr,          nullptr,
                            io_active_changed};
    link_manager_init(&s.m, &info, &io);
    computers_init(&s.m, nullptr, save_computer);
    link_frame_decoder_init(&s.deck_rx, nullptr, LINK_MAX_ENVELOPE);
    link_frame_decoder_init(&s.host_rx, nullptr, LINK_MAX_ENVELOPE);
    for (State::Ble &b : s.ble) {
        link_ble_init(&b.link, nullptr, b.ring, sizeof(b.ring));
        link_frame_decoder_init(&b.host_rx, nullptr, LINK_MAX_ENVELOPE);
    }
    s.ready = true;
}

void sim_link_free() {
    if (!s.ready) return;
    link_frame_decoder_free(&s.deck_rx);
    link_frame_decoder_free(&s.host_rx);
    for (State::Ble &b : s.ble) {
        link_ble_free(&b.link);
        link_frame_decoder_free(&b.host_rx);
    }
    if (s.pty >= 0) close(s.pty);
    if (s.pty_slave >= 0) close(s.pty_slave);
    s.pty = s.pty_slave = -1;
    s.ready = false;
}

link_id_t sim_link_id(const std::string &name) {
    for (int i = 0; i < LINK_COUNT; i++)
        if (name == link_name((link_id_t)i)) return (link_id_t)i;
    throw std::runtime_error("unknown link '" + name + "' (usb, ble, ble2, ble3, wifi)");
}

void sim_link_up(link_id_t link, uint32_t now_ms) {
    s.host_seq[link] = 0;
    s.now = now_ms;
    if (link_is_ble(link)) {  // authenticated and subscribed to TX (the BLE task), then the loop task's poll
        link_ble_open(&ble_of(link).link);
        ble_loop();
        return;
    }
    if (link == LINK_USB) link_frame_decoder_reset(&s.deck_rx);
    link_manager_up(&s.m, link, now_ms);
}

void sim_link_down(link_id_t link) {
    if (link_is_ble(link)) {  // disconnected or unsubscribed
        link_ble_close(&ble_of(link).link);
        ble_loop();
        return;
    }
    link_manager_down(&s.m, link);
}

// Disconnect and reconnect before the loop task looks: it must still see down, then up.
void sim_link_ble_reconnect(uint32_t now_ms) {
    s.now = now_ms;
    s.host_seq[LINK_BLE] = 0;
    link_ble_close(&s.ble[0].link);
    link_ble_open(&s.ble[0].link);
    ble_loop();
}

void sim_link_ble_mtu(size_t mtu) { s.ble_mtu = mtu; }
void sim_link_ble_busy(int pieces) { s.ble_budget = pieces; }

void sim_link_ble_piece(const std::vector<uint8_t> &piece, uint32_t now_ms) {
    s.now = now_ms;
    link_ble_rx(&s.ble[0].link, piece.data(), piece.size());
    ble_loop();
}

void sim_link_host(link_id_t link, const json &j, uint32_t now_ms) {
    s.now = now_ms;
    deckpult_v0_Envelope e;
    envelope_from_json(j, &e);
    if (!j.contains("seq")) e.seq = s.host_seq[link] + 1;
    s.host_seq[link] = e.seq;
    std::vector<uint8_t> buf(LINK_MAX_ENVELOPE);
    pb_ostream_t os = pb_ostream_from_buffer(buf.data(), buf.size());
    bool ok = pb_encode(&os, deckpult_v0_Envelope_fields, &e);
    pb_release(deckpult_v0_Envelope_fields, &e);
    if (!ok) throw std::runtime_error("cannot encode host message " + j.dump());
    if (link == LINK_USB) {  // through the real frame codec, as the app writes it
        std::vector<uint8_t> frame(link_frame_max_size(os.bytes_written));
        size_t n = link_frame_encode(buf.data(), os.bytes_written, frame.data(), frame.size());
        link_frame_decoder_feed(&s.deck_rx, frame.data(), n, deck_frame, nullptr);
    } else if (link_is_ble(link)) {  // the same frame, written to RX in pieces of ATT MTU - 3
        std::vector<uint8_t> frame(link_frame_max_size(os.bytes_written));
        size_t n = link_frame_encode(buf.data(), os.bytes_written, frame.data(), frame.size());
        size_t piece = s.ble_mtu - 3;
        for (size_t at = 0; at < n; at += piece) link_ble_rx(&ble_of(link).link, frame.data() + at, std::min(piece, n - at));
        ble_loop();
    } else {
        link_manager_receive(&s.m, link, buf.data(), os.bytes_written, now_ms);
    }
}

void sim_link_usb_bytes(const std::vector<uint8_t> &bytes, uint32_t now_ms) {
    s.now = now_ms;
    link_frame_decoder_feed(&s.deck_rx, bytes.data(), bytes.size(), deck_frame, nullptr);
}

void sim_link_poll(uint32_t now_ms) {
    if (!s.ready) return;
    s.now = now_ms;
    ble_loop();
    link_manager_poll(&s.m, now_ms);
}

bool sim_link_key_event(const deckpult_v0_KeyEvent *event) { return s.ready && link_manager_send_key_event(&s.m, event); }
bool sim_link_encoder_event(const deckpult_v0_EncoderEvent *event) {
    return s.ready && link_manager_send_encoder_event(&s.m, event);
}
bool sim_link_question_answer(const deckpult_v0_QuestionAnswer *answer) {
    return s.ready && link_manager_send_question_answer(&s.m, answer);
}

const std::vector<std::string> &sim_link_sent() { return s.sent; }
void sim_link_clear_sent() {
    s.sent.clear();
    for (auto &r : s.received) r.clear();
}

const std::vector<std::vector<uint8_t>> &sim_link_received(link_id_t link) { return s.received[link]; }

std::vector<std::string> sim_link_ready() {
    std::vector<std::string> out;
    for (int i = 0; i < LINK_COUNT; i++)
        if (link_manager_ready(&s.m, (link_id_t)i)) out.push_back(link_name((link_id_t)i));
    return out;
}

bool sim_link_usb_clean() { return s.host_rx.frames == s.frames_written && s.host_rx.too_long == 0; }

void sim_link_log_line(const char *line) {
    if (!s.ready) return;
    std::string unit = std::string("log: ") + line + "\n";
    unit.push_back('\0');  // docs/LINK.md: 0x00 after every log line, so the app shows it at once
    usb_port_write(reinterpret_cast<const uint8_t *>(unit.data()), unit.size());
}

bool sim_link_open_pty() {
    int master, slave;
    char name[128];
    if (openpty(&master, &slave, name, nullptr, nullptr) != 0) {
        std::perror("openpty");
        return false;
    }
    struct termios t;
    if (tcgetattr(slave, &t) == 0) {  // raw bytes: no echo, no line editing, no CR/LF changes
        cfmakeraw(&t);
        tcsetattr(slave, TCSANOW, &t);
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    s.pty = master;
    s.pty_slave = slave;  // kept open, so the master does not see a hang-up while no app has the port
    std::printf("pty: %s\n", name);
    std::fflush(stdout);
    return true;
}

void sim_link_pty_poll(uint32_t now_ms) {
    if (s.pty < 0) return;
    s.now = now_ms;
    uint8_t buf[4096];
    for (;;) {
        ssize_t n = read(s.pty, buf, sizeof(buf));
        if (n <= 0) break;
        link_frame_decoder_feed(&s.deck_rx, buf, (size_t)n, deck_frame, nullptr);
    }
    if (!s.pty_out.empty()) pty_write(nullptr, 0);
}
