// Sessions and the link manager (firmware/src/link/link_session.c, link_manager.c) with the real deck core on a temp
// directory. A fake host speaks to the deck over a fake USB port (through the real frame codec, both ways) and a fake
// Wi-Fi link (envelope bytes; the encryption has its own test). Covers docs/LINK.md: opening on USB, rule 2, protocol
// mismatch, timeouts, sessions one after another, Error with in_reply_to, failover between two links, key events
// during failover (never twice), an upload interrupted by link loss, WifiConfig on the wrong link, two hosts, that
// the password and the link key never reach the log, and the answers of docs/EDITOR.md: LayoutState after HelloAck,
// after a commit and after a stored icon (before the next Pong), LayoutPage and IconChunk read-back (large envelopes
// framed while they are sent), errors with in_reply_to, an icon upload dropped with its link.
#include <algorithm>
#include <iterator>
#include <unistd.h>

#include "deck/deck_core.h"
#include "deck/deck_fs.h"
#include "link/link_frame.h"
#include "link/link_manager.h"
#include "link/wifi_logic.h"
#include "pb_decode.h"
#include "pb_encode.h"

#include "link_test_util.h"

namespace {

using Env = deckpult_v0_Envelope;

// ---- Fake host and links ------------------------------------------------------------------------------------------

struct Out {
    link_id_t link;
    Env env;  // released by clear_out() / world_free() (LayoutState and IconChunk have heap fields)
    size_t size;  // encoded bytes
};

struct World {
    link_manager_t m;
    deck_t *deck = nullptr;
    deck_store_t store;
    deck_fs_t fs;
    deck_fs_posix_t posix;
    char dir[256];
    uint32_t now = 1000;
    std::vector<Out> out;                    // what the deck sent, decoded
    std::vector<uint8_t> usb_wire;           // deck -> host bytes on the USB port (frames)
    link_frame_decoder_t host_rx;            // the host app's decoder for usb_wire
    link_frame_decoder_t deck_rx;            // the deck's decoder for bytes from the host
    bool refuse_send[LINK_COUNT] = {};       // a link whose queue is full
    int drops[LINK_COUNT] = {};
    int lost_calls = 0;
    std::vector<deckpult_v0_WifiConfig> configs;
    uint32_t host_seq[LINK_COUNT] = {};
    int owned_sends = 0;
    std::vector<bool> firmware;              // each Firmware message: did it come over a link that may update?
    int firmware_ends = 0;
};

void clear_out(World &w) {
    for (auto &o : w.out) pb_release(deckpult_v0_Envelope_fields, &o.env);
    w.out.clear();
}

World *g_world;

bool host_got_frame(void *ctx, uint8_t *data, size_t len, size_t) {
    auto *w = static_cast<World *>(ctx);
    Out o{LINK_USB, deckpult_v0_Envelope_init_zero, len};
    pb_istream_t is = pb_istream_from_buffer(data, len);
    CHECK(pb_decode(&is, deckpult_v0_Envelope_fields, &o.env));
    w->out.push_back(o);
    return false;
}

bool io_send(void *ctx, link_id_t link, const uint8_t *data, size_t len) {
    auto *w = static_cast<World *>(ctx);
    if (w->refuse_send[link]) return false;
    if (link == LINK_USB) {  // as on the device: one frame per envelope on the shared port, decoded by the "app"
        std::vector<uint8_t> frame(link_frame_max_size(len));
        size_t n = link_frame_encode(data, len, frame.data(), frame.size());
        CHECK(n > 0);
        w->usb_wire.insert(w->usb_wire.end(), frame.begin(), frame.begin() + (long)n);
        link_frame_decoder_feed(&w->host_rx, frame.data(), n, host_got_frame, w);
        return true;
    }
    Out o{link, deckpult_v0_Envelope_init_zero, len};
    pb_istream_t is = pb_istream_from_buffer(data, len);
    CHECK(pb_decode(&is, deckpult_v0_Envelope_fields, &o.env));
    w->out.push_back(o);
    return true;
}

// Large envelopes: USB through the streaming frame writer in pieces of changing size, as the USB task writes them.
bool io_send_owned(void *ctx, link_id_t link, uint8_t *data, size_t len) {
    auto *w = static_cast<World *>(ctx);
    w->owned_sends++;
    bool ok = !w->refuse_send[link];
    if (ok && link == LINK_USB) {
        link_frame_writer_t fw;
        link_frame_writer_init(&fw, data, len);
        uint8_t piece[97];
        size_t step = 1;
        while (size_t n = link_frame_writer_next(&fw, piece, step)) {
            w->usb_wire.insert(w->usb_wire.end(), piece, piece + n);
            link_frame_decoder_feed(&w->host_rx, piece, n, host_got_frame, w);
            step = (step + 13) % sizeof(piece) + 1;  // 1 to 97 bytes
        }
    } else if (ok) {
        Out o{link, deckpult_v0_Envelope_init_zero, len};
        pb_istream_t is = pb_istream_from_buffer(data, len);
        CHECK(pb_decode(&is, deckpult_v0_Envelope_fields, &o.env));
        w->out.push_back(o);
    }
    std::free(data);  // the transport owns it, also when it refuses
    return ok;
}

bool io_deck_state(void *ctx, bool due_only, deckpult_v0_LayoutState *out) {
    deck_t *deck = static_cast<World *>(ctx)->deck;
    if (due_only && !deck_take_state_due(deck)) return false;
    return deck_layout_state(deck, out);
}

bool io_deck_read_page(void *ctx, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf,
                       size_t *len, deckpult_v0_Error *error) {
    return deck_read_page(static_cast<World *>(ctx)->deck, req, headroom, buf, len, error);
}

bool io_deck_read_icon(void *ctx, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                       uint32_t *total, deckpult_v0_Error *error) {
    return deck_read_icon(static_cast<World *>(ctx)->deck, req, out, max, n, total, error);
}

void io_drop(void *ctx, link_id_t link) { static_cast<World *>(ctx)->drops[link]++; }

bool io_deck_message(void *ctx, const Env *msg, deckpult_v0_Error *error) {
    return deck_handle_host_message(static_cast<World *>(ctx)->deck, msg, error);
}

void io_deck_link_lost(void *ctx) {
    auto *w = static_cast<World *>(ctx);
    w->lost_calls++;
    deck_link_lost(w->deck);
}

bool io_wifi_config(void *ctx, const deckpult_v0_WifiConfig *c, deckpult_v0_Error *error) {
    if (!wifi_config_check(c, error)) return false;
    static_cast<World *>(ctx)->configs.push_back(*c);
    deck_log("wifi: network '%s' set", c->ssid);  // what the firmware logs: the ssid, never the secrets
    return true;
}

void io_firmware(void *ctx, const Env *, bool allowed, deckpult_v0_FirmwareStatus *answer) {
    static_cast<World *>(ctx)->firmware.push_back(allowed);
    answer->state = allowed ? deckpult_v0_FirmwareState_FIRMWARE_STATE_RECEIVING
                            : deckpult_v0_FirmwareState_FIRMWARE_STATE_REFUSED;
}
void io_firmware_link_lost(void *ctx) { static_cast<World *>(ctx)->firmware_ends++; }

void key_sink(void *, const deckpult_v0_KeyEvent *e) { link_manager_send_key_event(&g_world->m, e); }

void world_init(World &w) {
    g_world = &w;
    const char *base = std::getenv("TMPDIR");
    std::snprintf(w.dir, sizeof(w.dir), "%s/deckpult-link-XXXXXX", base && base[0] ? base : "/tmp");
    if (!mkdtemp(w.dir)) std::exit(2);
    deck_fs_posix_init(&w.fs, &w.posix, w.dir);
    deck_store_open(&w.store, &w.fs);
    deck_screen_t screen = {320, 480, false, DECK_SCREEN_MEDIUM};
    deck_sinks_t sinks = {nullptr, nullptr, key_sink, nullptr, nullptr, nullptr};
    w.deck = deck_create(&w.store, &screen, &sinks);
    link_device_info_t info = {};
    uint8_t mac[6] = {0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6};
    link_device_id(mac, info.device_id, sizeof(info.device_id));
    std::snprintf(info.board_id, sizeof(info.board_id), "lcdwiki-es3c35p");
    std::snprintf(info.firmware_version, sizeof(info.firmware_version), "0.0.0");
    info.width = 320;
    info.height = 480;
    info.shape = deckpult_v0_ScreenShape_SCREEN_SHAPE_RECT;
    info.capabilities.usb_hid = true;
    info.capabilities.ble = true;
    info.capabilities.wifi = true;
    info.capabilities.touch_points = 1;
    info.capabilities.psram = true;
    link_manager_io_t io = {&w,           io_send,       io_drop,           io_deck_message,  io_deck_link_lost, io_wifi_config,
                            nullptr,      io_send_owned, io_deck_state,     io_deck_read_page, io_deck_read_icon,
                            io_firmware,  io_firmware_link_lost, nullptr};
    link_manager_init(&w.m, &info, &io);
    link_frame_decoder_init(&w.host_rx, nullptr, LINK_MAX_ENVELOPE);
    link_frame_decoder_init(&w.deck_rx, nullptr, LINK_MAX_ENVELOPE);
}

void world_free(World &w) {
    clear_out(w);
    link_frame_decoder_free(&w.host_rx);
    link_frame_decoder_free(&w.deck_rx);
    deck_destroy(w.deck);
    deck_store_close(&w.store);
    std::string cmd = std::string("rm -rf '") + w.dir + "'";
    CHECK(std::system(cmd.c_str()) == 0);
}

struct DeckRx {
    World *w;
};
bool deck_got_frame(void *ctx, uint8_t *data, size_t len, size_t) {
    auto *w = static_cast<World *>(ctx);
    link_manager_receive(&w->m, LINK_USB, data, len, w->now);
    return false;
}

// The host sends one envelope on a link. seq 0 = the next one for that link.
void host_send(World &w, link_id_t link, Env e, uint32_t seq = 0) {
    e.seq = seq ? seq : ++w.host_seq[link];
    w.host_seq[link] = e.seq;
    static uint8_t buf[LINK_MAX_ENVELOPE];
    pb_ostream_t os = pb_ostream_from_buffer(buf, sizeof(buf));
    CHECK(pb_encode(&os, deckpult_v0_Envelope_fields, &e));
    if (link == LINK_USB) {
        std::vector<uint8_t> frame(link_frame_max_size(os.bytes_written));
        size_t n = link_frame_encode(buf, os.bytes_written, frame.data(), frame.size());
        link_frame_decoder_feed(&w.deck_rx, frame.data(), n, deck_got_frame, &w);
    } else {
        link_manager_receive(&w.m, link, buf, os.bytes_written, w.now);
    }
}

Env ping(uint64_t ts) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_ping_tag;
    e.body.ping.timestamp_ms = ts;
    return e;
}

Env hello_ack(const char *host_id, uint32_t version = deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_hello_ack_tag;
    e.body.hello_ack.protocol_version = version;
    std::snprintf(e.body.hello_ack.host_name, sizeof(e.body.hello_ack.host_name), "Mac mini");
    std::snprintf(e.body.hello_ack.app_version, sizeof(e.body.hello_ack.app_version), "0.0.0");
    std::snprintf(e.body.hello_ack.host_id, sizeof(e.body.hello_ack.host_id), "%s", host_id);
    return e;
}

Env active_page(const char *page) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_active_page_tag;
    std::snprintf(e.body.active_page.page_id, sizeof(e.body.active_page.page_id), "%s", page);
    return e;
}

Env layout_begin(uint32_t revision, uint32_t pages) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_layout_begin_tag;
    std::snprintf(e.body.layout_begin.layout_id, sizeof(e.body.layout_begin.layout_id), "test");
    e.body.layout_begin.revision = revision;
    e.body.layout_begin.page_count = pages;
    return e;
}

deckpult_v0_Tile g_tiles[2];
Env layout_page(uint32_t revision, uint32_t index, const char *page_id) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_layout_page_tag;
    e.body.layout_page.revision = revision;
    e.body.layout_page.index = index;
    e.body.layout_page.has_page = true;
    deckpult_v0_Page &p = e.body.layout_page.page;
    std::snprintf(p.page_id, sizeof(p.page_id), "%s", page_id);
    for (int i = 0; i < 2; i++) {
        g_tiles[i] = deckpult_v0_Tile_init_zero;
        std::snprintf(g_tiles[i].key_id, sizeof(g_tiles[i].key_id), "k%d", i + 1);
        g_tiles[i].col = (uint32_t)i;
        g_tiles[i].col_span = g_tiles[i].row_span = 1;
        g_tiles[i].kind = deckpult_v0_TileKind_TILE_KIND_HOST;
    }
    p.tiles = g_tiles;  // only encoded, never released
    p.tiles_count = 2;
    return e;
}

Env layout_commit(uint32_t revision) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_layout_commit_tag;
    e.body.layout_commit.revision = revision;
    return e;
}

Env wifi_config(const char *ssid, const char *password, size_t key_size = 32) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_wifi_config_tag;
    deckpult_v0_WifiConfig &c = e.body.wifi_config;
    std::snprintf(c.ssid, sizeof(c.ssid), "%s", ssid);
    std::snprintf(c.password, sizeof(c.password), "%s", password);
    std::snprintf(c.host_id, sizeof(c.host_id), "host-a");
    std::snprintf(c.host_address, sizeof(c.host_address), "192.168.1.20");
    c.port = 52710;
    c.link_key.size = (pb_size_t)key_size;
    for (size_t i = 0; i < key_size; i++) c.link_key.bytes[i] = (uint8_t)(0xA0 + i);
    return e;
}

// Opens USB (and Wi-Fi) sessions up to READY with host `host_id`.
void open_usb(World &w, const char *host_id = "host-a") {
    link_manager_up(&w.m, LINK_USB, w.now);
    w.host_seq[LINK_USB] = 0;
    host_send(w, LINK_USB, ping(1));
    host_send(w, LINK_USB, hello_ack(host_id));
}

void open_wifi(World &w, const char *host_id = "host-a") {
    link_manager_up(&w.m, LINK_WIFI, w.now);  // the deck sends Hello at once
    w.host_seq[LINK_WIFI] = 0;
    host_send(w, LINK_WIFI, hello_ack(host_id));
}

int count(const World &w, link_id_t link, pb_size_t body) {
    return (int)std::count_if(w.out.begin(), w.out.end(),
                              [&](const Out &o) { return o.link == link && o.env.which_body == body; });
}

const Out *last(const World &w, pb_size_t body) {
    for (auto it = w.out.rbegin(); it != w.out.rend(); ++it)
        if (it->env.which_body == body) return &*it;
    return nullptr;
}

// ---- Tests ---------------------------------------------------------------------------------------------------------

void usb_opening() {
    std::printf("usb opening\n");
    World w;
    world_init(w);
    link_manager_up(&w.m, LINK_USB, w.now);
    CHECK(w.out.empty());  // never Hello unasked on USB

    // A message before the host opened a session is ignored.
    host_send(w, LINK_USB, ping(9), 5);
    CHECK(w.out.empty());

    // Ping seq 1 opens the session: answered with Hello, not Pong.
    host_send(w, LINK_USB, ping(7), 1);
    CHECK_EQ(w.out.size(), (size_t)1);
    const Env &h = w.out[0].env;
    CHECK_EQ(h.which_body, (pb_size_t)deckpult_v0_Envelope_hello_tag);
    CHECK_EQ(h.seq, 1u);
    CHECK_EQ(h.ack, 1u);
    CHECK_EQ(std::string(h.body.hello.device_id), std::string("dp-a1b2c3d4e5f6"));
    CHECK_EQ((int)h.body.hello.transport, (int)deckpult_v0_Transport_TRANSPORT_USB);
    CHECK_EQ(h.body.hello.protocol_version, (uint32_t)deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT);
    CHECK(h.body.hello.has_capabilities && h.body.hello.capabilities.wifi && h.body.hello.capabilities.usb_hid);
    CHECK_EQ(std::string(h.body.hello.board_id), std::string("lcdwiki-es3c35p"));
    CHECK_EQ(h.body.hello.width, 320u);
    CHECK(!link_manager_ready(&w.m, LINK_USB));

    // Rule 2: before HelloAck a deck message is refused with Error, in_reply_to its seq.
    host_send(w, LINK_USB, active_page("home"));
    const Out *err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE &&
          err->env.body.error.in_reply_to == 2);

    // Ping is valid before HelloAck: Pong with the same timestamp.
    host_send(w, LINK_USB, ping(4242));
    const Out *pong = last(w, deckpult_v0_Envelope_pong_tag);
    CHECK(pong && pong->env.body.pong.timestamp_ms == 4242);

    // HelloAck: READY, and the Wi-Fi status follows at once.
    host_send(w, LINK_USB, hello_ack("host-a"));
    CHECK(link_manager_ready(&w.m, LINK_USB));
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_USB);
    const Out *st = last(w, deckpult_v0_Envelope_wifi_status_tag);
    CHECK(st && st->env.body.wifi_status.state == deckpult_v0_WifiState_WIFI_STATE_OFF);

    // Deck errors answer with in_reply_to; seq numbers keep rising; ack is the host's last seq.
    host_send(w, LINK_USB, active_page("nope"));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB] && err->env.ack == w.host_seq[LINK_USB]);
    for (size_t i = 1; i < w.out.size(); i++) CHECK_EQ(w.out[i].env.seq, w.out[i - 1].env.seq + 1);

    // An undecodable frame (valid CRC, not protobuf) gets Error with in_reply_to 0.
    const uint8_t junk[] = {0xff, 0xff, 0xff};
    std::vector<uint8_t> frame(link_frame_max_size(sizeof(junk)));
    size_t n = link_frame_encode(junk, sizeof(junk), frame.data(), frame.size());
    size_t before = w.out.size();
    link_frame_decoder_feed(&w.deck_rx, frame.data(), n, deck_got_frame, &w);
    CHECK_EQ(w.out.size(), before + 1);
    CHECK(w.out.back().env.which_body == deckpult_v0_Envelope_error_tag && w.out.back().env.body.error.in_reply_to == 0);

    // Log text from the deck's own port never confuses the host's decoder: every frame the deck wrote decoded.
    CHECK_EQ(w.host_rx.frames, (uint32_t)w.out.size());
    world_free(w);
}

void sessions_and_timeouts() {
    std::printf("sessions and timeouts\n");
    World w;
    world_init(w);
    open_usb(w);
    CHECK(link_manager_ready(&w.m, LINK_USB));

    // Pings keep it alive; 15 s of silence drops it.
    for (int i = 0; i < 5; i++) {
        w.now += 5000;
        link_manager_poll(&w.m, w.now);
        host_send(w, LINK_USB, ping((uint64_t)w.now));
    }
    CHECK(link_manager_ready(&w.m, LINK_USB));
    w.now += 14999;
    link_manager_poll(&w.m, w.now);
    CHECK(link_manager_ready(&w.m, LINK_USB));
    w.now += 1;
    link_manager_poll(&w.m, w.now);
    CHECK(!link_manager_ready(&w.m, LINK_USB));
    CHECK_EQ((int)link_manager_session(&w.m, LINK_USB)->state, (int)LINK_SESSION_LISTENING);

    // Any decodable envelope counts as activity, even one refused by rule 2; undecodable bytes do not.
    host_send(w, LINK_USB, ping(1), 1);  // new session
    w.now += 10000;
    host_send(w, LINK_USB, active_page("home"));  // refused before HelloAck, but decodable
    w.now += 10000;
    link_manager_poll(&w.m, w.now);
    CHECK_EQ((int)link_manager_session(&w.m, LINK_USB)->state, (int)LINK_SESSION_HELLO_SENT);
    {
        const uint8_t junk[] = {0xff, 0xff, 0xff};
        std::vector<uint8_t> frame(link_frame_max_size(sizeof(junk)));
        size_t n = link_frame_encode(junk, sizeof(junk), frame.data(), frame.size());
        link_frame_decoder_feed(&w.deck_rx, frame.data(), n, deck_got_frame, &w);
    }
    w.now += 5000;
    link_manager_poll(&w.m, w.now);
    CHECK_EQ((int)link_manager_session(&w.m, LINK_USB)->state, (int)LINK_SESSION_LISTENING);

    // Sessions one after another: each starts at seq 1 with a fresh Hello; a half-sent layout is discarded.
    open_usb(w);
    host_send(w, LINK_USB, layout_begin(5, 2));
    host_send(w, LINK_USB, layout_page(5, 0, "a"));
    clear_out(w);
    host_send(w, LINK_USB, ping(3), 1);  // the app restarted
    CHECK_EQ(w.out.size(), (size_t)1);
    CHECK(w.out[0].env.which_body == deckpult_v0_Envelope_hello_tag && w.out[0].env.seq == 1);
    CHECK_EQ(w.lost_calls, 1);
    w.host_seq[LINK_USB] = 1;
    host_send(w, LINK_USB, hello_ack("host-a"));
    host_send(w, LINK_USB, layout_page(5, 1, "b"));
    const Out *err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT);

    // Protocol mismatch: only rule-2 messages; no key events on that link.
    link_manager_up(&w.m, LINK_USB, w.now);
    w.host_seq[LINK_USB] = 0;
    host_send(w, LINK_USB, ping(1));
    host_send(w, LINK_USB, hello_ack("host-a", 2));
    CHECK_EQ((int)link_manager_session(&w.m, LINK_USB)->state, (int)LINK_SESSION_MISMATCH);
    CHECK(!link_manager_ready(&w.m, LINK_USB));
    host_send(w, LINK_USB, layout_begin(6, 1));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB]);
    host_send(w, LINK_USB, ping(77));
    CHECK(last(w, deckpult_v0_Envelope_pong_tag)->env.body.pong.timestamp_ms == 77);
    deckpult_v0_KeyEvent k = deckpult_v0_KeyEvent_init_zero;
    CHECK(!link_manager_send_key_event(&w.m, &k));

    // Transport gone: nothing more is sent on it.
    link_manager_down(&w.m, LINK_USB);
    size_t before = w.out.size();
    host_send(w, LINK_USB, ping(1), 1);
    CHECK_EQ(w.out.size(), before);
    world_free(w);
}

// A committed layout with HOST tiles k1, k2 on page "p".
void commit_layout(World &w, link_id_t link, uint32_t revision) {
    host_send(w, link, layout_begin(revision, 1));
    host_send(w, link, layout_page(revision, 0, "p"));
    host_send(w, link, layout_commit(revision));
    CHECK_EQ(std::string(deck_current_page(w.deck)->page_id), std::string("p"));
}

void failover() {
    std::printf("failover and key events\n");
    World w;
    world_init(w);
    open_wifi(w);
    CHECK(w.out[0].link == LINK_WIFI && w.out[0].env.which_body == deckpult_v0_Envelope_hello_tag &&
          w.out[0].env.body.hello.transport == deckpult_v0_Transport_TRANSPORT_WIFI);
    commit_layout(w, LINK_WIFI, 1);
    open_usb(w);
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_USB);

    // Best link: USB. Each event once, on USB only.
    clear_out(w);
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_DOWN);
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_UP);
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_key_event_tag), 2);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_key_event_tag), 0);

    // USB dies between DOWN and UP: UP goes on Wi-Fi; DOWN is not sent again.
    clear_out(w);
    deck_press(w.deck, "k2", deckpult_v0_PressType_PRESS_TYPE_DOWN);
    link_manager_down(&w.m, LINK_USB);
    deck_press(w.deck, "k2", deckpult_v0_PressType_PRESS_TYPE_UP);
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_key_event_tag), 1);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_key_event_tag), 1);
    CHECK(last(w, deckpult_v0_Envelope_key_event_tag)->env.body.key_event.press == deckpult_v0_PressType_PRESS_TYPE_UP);

    // The best link cannot take it (queue full): the event is lost, not moved to another link.
    open_usb(w);
    clear_out(w);
    w.refuse_send[LINK_USB] = true;
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_DOWN);
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_UP);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_key_event_tag), 0);
    CHECK_EQ(w.m.key_events_lost, 2u);
    w.refuse_send[LINK_USB] = false;

    // Host messages are taken from every link to the active host; Wi-Fi still works while USB is best.
    host_send(w, LINK_WIFI, active_page("p"));
    CHECK(last(w, deckpult_v0_Envelope_error_tag) == nullptr);

    // The caller's clock can be a moment older than the last envelope (seen on a board): that is not a timeout.
    link_manager_poll(&w.m, w.now - 1);
    CHECK(link_manager_ready(&w.m, LINK_USB));
    CHECK(link_manager_ready(&w.m, LINK_WIFI));
    CHECK_EQ(w.drops[LINK_WIFI], 0);

    // Wi-Fi times out too: the transport is asked to close; then no link: presses are lost, counted.
    link_manager_down(&w.m, LINK_USB);
    w.now += LINK_TIMEOUT_MS;
    link_manager_poll(&w.m, w.now);
    CHECK_EQ(w.drops[LINK_WIFI], 1);
    CHECK_EQ(link_manager_best(&w.m), -1);
    uint32_t lost = w.m.key_events_lost;
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_DOWN);
    deck_press(w.deck, "k1", deckpult_v0_PressType_PRESS_TYPE_UP);
    CHECK_EQ(w.m.key_events_lost, lost + 2);

    // An undecodable Wi-Fi message ends that connection (no Error answer on Wi-Fi).
    open_wifi(w);
    size_t before = w.out.size();
    const uint8_t junk[] = {0xff, 0xff};
    link_manager_receive(&w.m, LINK_WIFI, junk, sizeof(junk), w.now);
    CHECK_EQ(w.out.size(), before);
    CHECK_EQ(w.drops[LINK_WIFI], 2);
    CHECK(!link_manager_ready(&w.m, LINK_WIFI));
    world_free(w);
}

void interrupted_upload() {
    std::printf("upload interrupted by link loss\n");
    World w;
    world_init(w);
    open_usb(w);
    open_wifi(w);

    // Upload on Wi-Fi; USB dies meanwhile: the upload goes on.
    host_send(w, LINK_WIFI, layout_begin(3, 2));
    host_send(w, LINK_WIFI, layout_page(3, 0, "a"));
    link_manager_down(&w.m, LINK_USB);
    CHECK_EQ(w.lost_calls, 0);
    host_send(w, LINK_WIFI, layout_page(3, 1, "b"));
    host_send(w, LINK_WIFI, layout_commit(3));
    CHECK_EQ(std::string(deck_manifest(w.deck)->layout_id), std::string("test"));
    CHECK_EQ(deck_manifest(w.deck)->revision, 3u);
    CHECK(last(w, deckpult_v0_Envelope_error_tag) == nullptr);

    // Upload on USB; USB dies: staged pages are discarded; a commit on Wi-Fi then fails, the old layout stays.
    open_usb(w);
    host_send(w, LINK_USB, layout_begin(4, 1));
    host_send(w, LINK_USB, layout_page(4, 0, "c"));
    link_manager_down(&w.m, LINK_USB);
    CHECK_EQ(w.lost_calls, 1);
    host_send(w, LINK_WIFI, layout_commit(4));
    const Out *err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->link == LINK_WIFI && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_WIFI]);
    CHECK_EQ(deck_manifest(w.deck)->revision, 3u);

    // The host switches links in the middle (USB plugged in during a Wi-Fi upload): the upload follows the link
    // of its latest message; Wi-Fi dying afterwards does not discard it.
    open_usb(w);
    host_send(w, LINK_WIFI, layout_begin(5, 2));
    host_send(w, LINK_WIFI, layout_page(5, 0, "d"));
    host_send(w, LINK_USB, layout_page(5, 1, "e"));
    link_manager_down(&w.m, LINK_WIFI);
    host_send(w, LINK_USB, layout_commit(5));
    CHECK_EQ(deck_manifest(w.deck)->revision, 5u);

    // A timeout on the upload's link discards it, as a lost link does.
    open_wifi(w);
    host_send(w, LINK_WIFI, layout_begin(6, 1));
    int lost = w.lost_calls;
    for (int i = 0; i < 3; i++) {  // USB stays alive, Wi-Fi goes silent
        w.now += 6000;
        host_send(w, LINK_USB, ping(i));
        link_manager_poll(&w.m, w.now);
    }
    CHECK_EQ(w.lost_calls, lost + 1);
    CHECK(link_manager_ready(&w.m, LINK_USB));
    world_free(w);
}

bool log_contains(const std::string &needle) {
    for (const auto &l : g_log)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

void wifi_config_rules() {
    std::printf("WifiConfig and two hosts\n");
    World w;
    world_init(w);
    g_log.clear();
    const char *password = "Sup3r-Secret-Passw0rd";
    open_usb(w);
    open_wifi(w);

    // Over Wi-Fi: refused (docs/LINK.md: only USB or Bluetooth).
    host_send(w, LINK_WIFI, wifi_config("HomeNet", password));
    const Out *err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->link == LINK_WIFI && err->env.body.error.in_reply_to == w.host_seq[LINK_WIFI]);
    CHECK(w.configs.empty());

    // Over USB: taken. A bad key length is refused with an Error.
    host_send(w, LINK_USB, wifi_config("HomeNet", password, 16));
    CHECK(w.configs.empty());
    CHECK(last(w, deckpult_v0_Envelope_error_tag)->link == LINK_USB);
    host_send(w, LINK_USB, wifi_config("HomeNet", password));
    CHECK_EQ(w.configs.size(), (size_t)1);

    // Status changes go to the best link, once per change.
    deckpult_v0_WifiStatus s = deckpult_v0_WifiStatus_init_zero;
    s.state = deckpult_v0_WifiState_WIFI_STATE_CONNECTING;
    std::snprintf(s.ssid, sizeof(s.ssid), "HomeNet");
    clear_out(w);
    link_manager_set_wifi_status(&w.m, &s);
    link_manager_set_wifi_status(&w.m, &s);
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_wifi_status_tag), 1);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_wifi_status_tag), 0);

    // Two hosts: USB to host A, Wi-Fi to host B. The deck talks to A (best link); B's messages get Error, its pings
    // are answered.
    link_manager_down(&w.m, LINK_WIFI);
    open_wifi(w, "host-b");
    host_send(w, LINK_WIFI, active_page("home"));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->link == LINK_WIFI && std::string(err->env.body.error.message).find("another computer") == 0);
    host_send(w, LINK_WIFI, ping(5));
    CHECK(last(w, deckpult_v0_Envelope_pong_tag)->link == LINK_WIFI);
    // USB gone: B is the active host now.
    link_manager_down(&w.m, LINK_USB);
    clear_out(w);
    host_send(w, LINK_WIFI, active_page("home"));
    CHECK(last(w, deckpult_v0_Envelope_error_tag) == nullptr);

    // Neither the password nor the key reached the log, in any form.
    std::string key_hex;
    for (int i = 0; i < 32; i++) {
        char b[3];
        std::snprintf(b, sizeof(b), "%02x", 0xA0 + i);
        key_hex += b;
    }
    std::string key_raw;
    for (int i = 0; i < 32; i++) key_raw += (char)(0xA0 + i);
    std::string key_hex_upper = key_hex;
    for (auto &ch : key_hex_upper) ch = (char)std::toupper(ch);
    CHECK(!g_log.empty());
    CHECK(log_contains("HomeNet"));  // the ssid may be logged
    CHECK(!log_contains(password));
    CHECK(!log_contains(key_hex.substr(0, 8)));
    CHECK(!log_contains(key_hex_upper.substr(0, 8)));
    CHECK(!log_contains(key_raw.substr(0, 4)));
    world_free(w);
}


// ---- docs/EDITOR.md answers ----------------------------------------------------------------------------------------

const char *g_icons_dir;

std::vector<uint8_t> icon_file(const char *id) {
    std::string path = std::string(g_icons_dir) + "/good/" + id + ".dpi";
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::printf("cannot read %s\n", path.c_str());
        std::exit(2);
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

Env icon_chunk(const char *id, const std::vector<uint8_t> &file, size_t offset, size_t n) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_icon_chunk_tag;
    deckpult_v0_IconChunk &c = e.body.icon_chunk;
    std::snprintf(c.icon_id, sizeof(c.icon_id), "%s", id);
    c.offset = (uint32_t)offset;
    c.total_size = (uint32_t)file.size();
    static std::vector<uint8_t> storage;  // only encoded, never released
    storage.resize(PB_BYTES_ARRAY_T_ALLOCSIZE(n));
    c.data = reinterpret_cast<pb_bytes_array_t *>(storage.data());
    c.data->size = (pb_size_t)n;
    std::memcpy(c.data->bytes, file.data() + offset, n);
    return e;
}

Env page_request(uint32_t revision, uint32_t index) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_layout_page_request_tag;
    e.body.layout_page_request.revision = revision;
    e.body.layout_page_request.index = index;
    return e;
}

Env icon_request(const char *id, uint32_t offset) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_icon_request_tag;
    std::snprintf(e.body.icon_request.icon_id, sizeof(e.body.icon_request.icon_id), "%s", id);
    e.body.icon_request.offset = offset;
    return e;
}

// Bodies sent on `link`, in order, as names ("layout_state", "pong", ...).
std::string bodies(const World &w, link_id_t link) {
    std::string out;
    for (const auto &o : w.out) {
        if (o.link != link) continue;
        const char *name = "?";
        switch (o.env.which_body) {
            case deckpult_v0_Envelope_hello_tag: name = "hello"; break;
            case deckpult_v0_Envelope_wifi_status_tag: name = "wifi_status"; break;
            case deckpult_v0_Envelope_layout_state_tag: name = "layout_state"; break;
            case deckpult_v0_Envelope_layout_page_tag: name = "layout_page"; break;
            case deckpult_v0_Envelope_icon_chunk_tag: name = "icon_chunk"; break;
            case deckpult_v0_Envelope_pong_tag: name = "pong"; break;
            case deckpult_v0_Envelope_error_tag: name = "error"; break;
            case deckpult_v0_Envelope_key_event_tag: name = "key_event"; break;
        }
        out += (out.empty() ? "" : " ") + std::string(name);
    }
    return out;
}

std::string missing(const deckpult_v0_LayoutState &s) {
    std::string out;
    for (pb_size_t i = 0; i < s.missing_icons_count; i++) out += (i ? "," : "") + std::string(s.missing_icons[i]);
    return out;
}

// A page of `tiles` HOST tiles with long labels and the given icon (about 75 bytes a tile).
deckpult_v0_Tile g_big_tiles[400];
Env big_page(uint32_t revision, uint32_t index, const char *page_id, int tiles, const char *icon) {
    Env e = layout_page(revision, index, page_id);
    for (int i = 0; i < tiles; i++) {
        deckpult_v0_Tile &t = g_big_tiles[i];
        t = deckpult_v0_Tile_init_zero;
        std::snprintf(t.key_id, sizeof(t.key_id), "key-%03d", i);
        std::snprintf(t.label, sizeof(t.label), "A long label for tile number %03d of this page", i);
        std::snprintf(t.icon_id, sizeof(t.icon_id), "%s", icon);
        t.kind = deckpult_v0_TileKind_TILE_KIND_HOST;
        t.col = (uint32_t)(i % 8);
        t.row = (uint32_t)(i / 8 % 8);
    }
    e.body.layout_page.page.tiles = g_big_tiles;
    e.body.layout_page.page.tiles_count = (pb_size_t)tiles;
    return e;
}

void editor_answers() {
    std::printf("LayoutState, LayoutPage and IconChunk answers\n");
    const char *icon = "i-21bd9cfb530eb09733ae";  // 80x80, 7 436 bytes
    std::vector<uint8_t> file = icon_file(icon);
    World w;
    world_init(w);

    // After HelloAck on the best link: WifiStatus, then LayoutState (the default layout, revision 0).
    open_wifi(w);
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("hello wifi_status layout_state"));
    const Out *st = last(w, deckpult_v0_Envelope_layout_state_tag);
    CHECK(st && st->env.body.layout_state.revision == 0 && st->env.body.layout_state.page_count == 2);
    open_usb(w);  // USB becomes the best link: it gets its own
    CHECK_EQ(bodies(w, LINK_USB), std::string("hello wifi_status layout_state"));
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_layout_state_tag), 1);
    // A link that is not the best gets none after its HelloAck.
    clear_out(w);
    link_manager_down(&w.m, LINK_WIFI);
    open_wifi(w);
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("hello"));

    // A commit that takes effect: LayoutState on the commit's link (Wi-Fi here) before the Pong of the next Ping.
    clear_out(w);
    host_send(w, LINK_WIFI, layout_begin(7, 2));
    host_send(w, LINK_WIFI, big_page(7, 0, "big", 320, icon));  // ~30 KB: near docs/LINK.md rule 5
    host_send(w, LINK_WIFI, layout_page(7, 1, "small"));
    host_send(w, LINK_WIFI, layout_commit(7));
    host_send(w, LINK_WIFI, ping(70));
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("layout_state pong"));
    CHECK_EQ(bodies(w, LINK_USB), std::string(""));
    st = last(w, deckpult_v0_Envelope_layout_state_tag);
    CHECK(st && st->env.body.layout_state.revision == 7 && missing(st->env.body.layout_state) == icon);
    // A refused commit owes none.
    clear_out(w);
    host_send(w, LINK_WIFI, layout_commit(8));
    host_send(w, LINK_WIFI, ping(71));
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("error pong"));

    // The icon in chunks over USB, each confirmed with Ping: LayoutState only after the last, before its Pong.
    clear_out(w);
    for (size_t at = 0, i = 0; at < file.size(); at += 4096, i++) {
        host_send(w, LINK_USB, icon_chunk(icon, file, at, std::min<size_t>(4096, file.size() - at)));
        host_send(w, LINK_USB, ping(100 + i));
    }
    CHECK_EQ(bodies(w, LINK_USB), std::string("pong layout_state pong"));
    st = last(w, deckpult_v0_Envelope_layout_state_tag);
    CHECK(st && st->env.body.layout_state.missing_icons_count == 0);

    // LayoutPage read-back on USB: a ~30 KB envelope, framed on the way out; the page is the one stored.
    clear_out(w);
    int owned = w.owned_sends;
    host_send(w, LINK_USB, page_request(7, 0));
    CHECK_EQ(bodies(w, LINK_USB), std::string("layout_page"));
    CHECK_EQ(w.owned_sends, owned + 1);
    const Out *lp = last(w, deckpult_v0_Envelope_layout_page_tag);
    CHECK(lp && lp->size > 25000 && lp->size <= LINK_MAX_ENVELOPE);
    if (lp) {
        const deckpult_v0_LayoutPage &p = lp->env.body.layout_page;
        CHECK(p.revision == 7 && p.index == 0 && p.has_page && p.page.tiles_count == 320);
        CHECK_EQ(std::string(p.page.page_id), std::string("big"));
        CHECK_EQ(std::string(p.page.tiles[319].label), std::string("A long label for tile number 319 of this page"));
        CHECK(lp->env.seq > 0 && lp->env.ack == w.host_seq[LINK_USB]);  // a normal envelope of the session
    }
    // On Wi-Fi too (index 1 is small).
    host_send(w, LINK_WIFI, page_request(7, 1));
    lp = last(w, deckpult_v0_Envelope_layout_page_tag);
    CHECK(lp && lp->link == LINK_WIFI && lp->env.body.layout_page.index == 1);
    // Errors, each with in_reply_to: another revision, an index past the end, an unknown icon, past its end.
    clear_out(w);
    host_send(w, LINK_USB, page_request(6, 0));
    const Out *err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB]);
    host_send(w, LINK_USB, page_request(7, 2));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB]);
    host_send(w, LINK_USB, icon_request("i-00000000000000000000", 0));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB]);
    host_send(w, LINK_USB, icon_request(icon, (uint32_t)file.size()));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_USB]);
    CHECK_EQ(bodies(w, LINK_USB), std::string("error error error error"));

    // IconRequest read-back: chunks of 4 096 bytes, total_size, the bytes as uploaded.
    clear_out(w);
    std::vector<uint8_t> got;
    for (uint32_t at = 0; at < file.size();) {
        host_send(w, LINK_USB, icon_request(icon, at));
        const Out *c = last(w, deckpult_v0_Envelope_icon_chunk_tag);
        if (!c || !c->env.body.icon_chunk.data) break;
        const deckpult_v0_IconChunk &ic = c->env.body.icon_chunk;
        CHECK(ic.offset == at && ic.total_size == file.size() && ic.data->size <= 4096);
        CHECK_EQ(std::string(ic.icon_id), std::string(icon));
        got.insert(got.end(), ic.data->bytes, ic.data->bytes + ic.data->size);
        at += ic.data->size;
    }
    CHECK(got == file);
    CHECK_EQ(bodies(w, LINK_USB), std::string("icon_chunk icon_chunk"));
    CHECK(w.host_rx.too_long == 0);

    // A transport that cannot take a large envelope loses it (the app's 15 s timeout covers it); nothing leaks.
    w.refuse_send[LINK_USB] = true;
    host_send(w, LINK_USB, page_request(7, 0));
    w.refuse_send[LINK_USB] = false;

    // An icon upload goes with its link: USB lost in the middle, the next chunk on Wi-Fi is refused.
    clear_out(w);
    std::vector<uint8_t> other = icon_file("i-293571917e56fe95789a");
    host_send(w, LINK_USB, icon_chunk("i-293571917e56fe95789a", other, 0, 500));
    int lost = w.lost_calls;
    link_manager_down(&w.m, LINK_USB);
    CHECK_EQ(w.lost_calls, lost + 1);
    host_send(w, LINK_WIFI, icon_chunk("i-293571917e56fe95789a", other, 500, other.size() - 500));
    err = last(w, deckpult_v0_Envelope_error_tag);
    CHECK(err && err->link == LINK_WIFI && err->env.body.error.code == deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK &&
          err->env.body.error.in_reply_to == w.host_seq[LINK_WIFI]);
    // Sent again from the start on Wi-Fi: stored; the LayoutState goes on Wi-Fi.
    clear_out(w);
    host_send(w, LINK_WIFI, icon_chunk("i-293571917e56fe95789a", other, 0, other.size()));
    host_send(w, LINK_WIFI, ping(200));
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("layout_state pong"));

    // The best link is lost: the next best gets a LayoutState (a send or pull starts again there); losing a link that
    // is not the best sends nothing.
    open_usb(w);
    clear_out(w);
    link_manager_down(&w.m, LINK_USB);
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("layout_state"));
    open_usb(w);
    open_wifi(w);
    clear_out(w);
    link_manager_down(&w.m, LINK_WIFI);
    CHECK_EQ(bodies(w, LINK_USB), std::string(""));
    // The best link times out (USB: the session restarts, the port stays): Wi-Fi gets it.
    open_wifi(w);
    clear_out(w);
    w.now += LINK_TIMEOUT_MS / 2;
    host_send(w, LINK_WIFI, ping(300));
    w.now += LINK_TIMEOUT_MS / 2 + 1;
    host_send(w, LINK_WIFI, ping(301));
    link_manager_poll(&w.m, w.now);
    CHECK_EQ(bodies(w, LINK_WIFI), std::string("pong pong layout_state"));
    CHECK_EQ(bodies(w, LINK_USB), std::string(""));
    world_free(w);
}

// docs/FIRMWARE-UPDATE.md: over USB only, one FirmwareStatus per message, also on a protocol mismatch, over with the session.
void firmware_messages() {
    std::printf("firmware messages\n");
    World w;
    world_init(w);
    Env finish = deckpult_v0_Envelope_init_zero;
    finish.which_body = deckpult_v0_Envelope_firmware_finish_tag;
    link_manager_up(&w.m, LINK_USB, w.now);
    host_send(w, LINK_USB, ping(1));
    clear_out(w);
    host_send(w, LINK_USB, finish);  // no HelloAck yet
    CHECK_EQ(bodies(w, LINK_USB), std::string("error"));
    CHECK(w.firmware.empty());

    host_send(w, LINK_USB, hello_ack("host-a", 99));  // the protocol differs: only an update helps
    clear_out(w);
    host_send(w, LINK_USB, finish);
    host_send(w, LINK_USB, active_page("p"));
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_firmware_status_tag), 1);
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_error_tag), 1);
    CHECK(w.firmware == std::vector<bool>({true}));

    open_usb(w);
    open_wifi(w);
    clear_out(w);
    host_send(w, LINK_USB, finish);
    host_send(w, LINK_WIFI, finish);
    CHECK(w.firmware == std::vector<bool>({true, true, false}));
    const Out *answer = last(w, deckpult_v0_Envelope_firmware_status_tag);
    CHECK(answer && answer->link == LINK_WIFI &&
          answer->env.body.firmware_status.state == deckpult_v0_FirmwareState_FIRMWARE_STATE_REFUSED);

    int ends = w.firmware_ends;
    link_manager_down(&w.m, LINK_WIFI);
    CHECK_EQ(w.firmware_ends, ends);
    link_manager_down(&w.m, LINK_USB);
    CHECK_EQ(w.firmware_ends, ends + 1);
    world_free(w);
}

}  // namespace

void choosing_a_computer() {
    std::printf("choosing the active computer\n");
    World w;
    world_init(w);
    open_usb(w);
    open_wifi(w, "host-b");
    link_host_t hosts[LINK_COUNT];
    CHECK_EQ(link_manager_hosts(&w.m, hosts), 2);
    CHECK(hosts[0].active && !hosts[1].active && std::string(hosts[1].id) == "host-b");
    std::string a = hosts[0].id;
    CHECK(link_manager_hid_allowed(&w.m, LINK_USB) && link_manager_hid_allowed(&w.m, LINK_BLE));

    // B is chosen: it learns the layout and is heard, A is refused, and no keystroke goes to A or to a computer nobody
    // knows. What A had sent for itself is dropped.
    int lost = w.lost_calls;
    clear_out(w);
    link_manager_choose(&w.m, "host-b");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_WIFI);
    CHECK_EQ(w.lost_calls, lost + 1);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_layout_state_tag), 1);
    CHECK(!link_manager_hid_allowed(&w.m, LINK_USB) && !link_manager_hid_allowed(&w.m, LINK_BLE));
    host_send(w, LINK_USB, active_page("home"));
    CHECK(last(w, deckpult_v0_Envelope_error_tag) && last(w, deckpult_v0_Envelope_error_tag)->link == LINK_USB);
    clear_out(w);
    host_send(w, LINK_WIFI, active_page("home"));
    CHECK(last(w, deckpult_v0_Envelope_error_tag) == nullptr);

    // B goes: A takes over by itself. B comes back: it is still the choice.
    link_manager_down(&w.m, LINK_WIFI);
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_USB);
    CHECK(link_manager_hid_allowed(&w.m, LINK_USB));
    CHECK_EQ(w.lost_calls, lost + 2);
    CHECK_EQ(link_manager_hosts(&w.m, hosts), 1);
    open_wifi(w, "host-b");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_WIFI);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_layout_state_tag), 1);

    // One computer on two links is one computer, and its best link is used.
    link_manager_down(&w.m, LINK_WIFI);
    link_manager_choose(&w.m, a.c_str());
    open_wifi(w, a.c_str());
    CHECK_EQ(link_manager_hosts(&w.m, hosts), 1);
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_USB);
    world_free(w);
}

void ready_on(World &w, link_id_t link, const char *host_id) {
    link_manager_up(&w.m, link, w.now);
    w.host_seq[link] = 0;
    host_send(w, link, ping(1));
    host_send(w, link, hello_ack(host_id));
    CHECK(link_manager_ready(&w.m, link));
}

void several_on_bluetooth() {
    std::printf("several computers on Bluetooth\n");
    World w;
    world_init(w);
    link_host_t hosts[LINK_COUNT];
    ready_on(w, LINK_BLE_2, "host-b");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_BLE_2);
    // The active computer has a Bluetooth link: slots without a session are other computers.
    CHECK(link_manager_hid_allowed(&w.m, LINK_BLE_2) && !link_manager_hid_allowed(&w.m, LINK_BLE) &&
          !link_manager_hid_allowed(&w.m, LINK_BLE_3));

    // A computer that arrives in a lower slot does not take over from the one in use, and is refused.
    int lost = w.lost_calls;
    ready_on(w, LINK_BLE, "host-a");
    ready_on(w, LINK_BLE_3, "host-c");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_BLE_2);
    CHECK_EQ(w.lost_calls, lost);
    CHECK_EQ(link_manager_hosts(&w.m, hosts), 3);
    CHECK(!hosts[0].active && hosts[1].active && !hosts[2].active);
    clear_out(w);
    host_send(w, LINK_BLE, active_page("home"));
    CHECK(last(w, deckpult_v0_Envelope_error_tag) && last(w, deckpult_v0_Envelope_error_tag)->link == LINK_BLE);

    // Each choice moves key events and reports to that computer's connection alone.
    const link_id_t links[] = {LINK_BLE, LINK_BLE_3, LINK_BLE_2};
    const char *ids[] = {"host-a", "host-c", "host-b"};
    for (int i = 0; i < 3; i++) {
        clear_out(w);
        link_manager_choose(&w.m, ids[i]);
        CHECK_EQ(link_manager_best(&w.m), (int)links[i]);
        CHECK_EQ(count(w, links[i], deckpult_v0_Envelope_layout_state_tag), 1);
        for (int l = LINK_BLE; l < LINK_BLE + LINK_BLE_COUNT; l++)
            CHECK_EQ(link_manager_hid_allowed(&w.m, (link_id_t)l), l == (int)links[i]);
    }

    // The chosen one goes: another takes over and stays until the chosen one is back, in whatever slot.
    link_manager_down(&w.m, LINK_BLE_2);
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_BLE);
    link_manager_down(&w.m, LINK_BLE);
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_BLE_3);
    ready_on(w, LINK_BLE, "host-b");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_BLE);

    // The active computer also on USB: USB carries its messages, its own Bluetooth link may still carry keys.
    ready_on(w, LINK_USB, "host-b");
    CHECK_EQ(link_manager_best(&w.m), (int)LINK_USB);
    CHECK(link_manager_hid_allowed(&w.m, LINK_BLE) && !link_manager_hid_allowed(&w.m, LINK_BLE_2) &&
          !link_manager_hid_allowed(&w.m, LINK_BLE_3));
    world_free(w);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::printf("usage: link_manager_test <tests/icons>\n");
        return 2;
    }
    g_icons_dir = argv[1];
    g_print_log = std::getenv("LINK_TEST_LOG") != nullptr;  // quiet unless asked
    usb_opening();
    sessions_and_timeouts();
    failover();
    interrupted_upload();
    wifi_config_rules();
    choosing_a_computer();
    several_on_bluetooth();
    editor_answers();
    firmware_messages();
    return test_summary("link_manager");
}
