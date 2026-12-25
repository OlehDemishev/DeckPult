// Bluetooth data link bytes (firmware/src/link/link_ble.c): RX pieces of random sizes through the frame decoder, TX
// cut to ATT MTU - 3 (23, 247, 256) and never across a frame, a lost piece costing exactly one frame, a busy stack and
// retries, full TX ring and full inbox (receive memory returned), reconnects in the middle of a frame, generations
// (nothing of an old connection reaches a new one, down before up), both sides on two threads, and the link manager on
// top: failover USB -> Bluetooth -> Wi-Fi, WifiConfig over Bluetooth, an upload lost on a fast reconnect.
#include <atomic>
#include <random>
#include <thread>

#include "link/link_ble.h"
#include "link/link_frame.h"
#include "link/link_manager.h"
#include "link/wifi_logic.h"
#include "pb_decode.h"
#include "pb_encode.h"

#include "link_test_util.h"

namespace {

using Bytes = std::vector<uint8_t>;

std::mt19937 g_rng(20261217);

size_t rnd(size_t lo, size_t hi) { return std::uniform_int_distribution<size_t>(lo, hi)(g_rng); }

// Receive memory that counts what is in use, like the firmware's shared budget; `limit` 0 = no limit.
struct Budget {
    std::atomic<long> used{0};
    long limit = 0;
};

void *budget_grow(void *ctx, void *p, size_t old_size, size_t new_size) {
    auto *b = static_cast<Budget *>(ctx);
    if (b->limit && b->used.load() - (long)old_size + (long)new_size > b->limit) return nullptr;
    void *q = std::realloc(p, new_size);
    if (q) b->used += (long)new_size - (long)old_size;
    return q;
}

void budget_release(void *ctx, void *p, size_t size) {
    std::free(p);
    static_cast<Budget *>(ctx)->used -= (long)size;
}

Bytes payload(size_t len, uint32_t tag) {
    Bytes b(len);
    for (size_t i = 0; i < len; i++) b[i] = (uint8_t)(tag * 31 + i * 7 + (i >> 8));
    if (len >= 4) std::memcpy(b.data(), &tag, 4);  // tells envelopes apart (and holds zero bytes, which COBS must carry)
    return b;
}

Bytes frame_of(const Bytes &env) {
    Bytes f(link_frame_max_size(env.size()));
    f.resize(link_frame_encode(env.data(), env.size(), f.data(), f.size()));
    return f;
}

// A loop side that records what it got.
struct Loop {
    std::vector<std::string> events;  // "up", "down"
    std::vector<Bytes> envelopes;
};

void sink_transport(void *ctx, bool up) { static_cast<Loop *>(ctx)->events.push_back(up ? "up" : "down"); }
void sink_envelope(void *ctx, const uint8_t *d, size_t n) { static_cast<Loop *>(ctx)->envelopes.emplace_back(d, d + n); }

link_ble_sink_t sink_of(Loop &l) { return {&l, sink_transport, sink_envelope}; }

void poll_all(link_ble_t *b, Loop &l) {
    link_ble_sink_t s = sink_of(l);
    link_ble_poll(b, 1000, &s);
}

// The host app's side of TX: pieces as the stack delivers them, then its decoder.
struct Host {
    std::vector<Bytes> pieces;
    int busy_every = 0;  // every n-th attempt finds no buffer
    int fail_piece = -1; // this attempt is refused for good
    int attempts = 0;
};

link_ble_piece_result_t host_piece(void *ctx, const uint8_t *p, size_t n) {
    auto *h = static_cast<Host *>(ctx);
    int a = h->attempts++;
    if (h->busy_every && a % h->busy_every == h->busy_every - 1) return LINK_BLE_PIECE_BUSY;
    if (a == h->fail_piece) return LINK_BLE_PIECE_FAILED;
    h->pieces.emplace_back(p, p + n);
    return LINK_BLE_PIECE_SENT;
}

bool collect(void *ctx, uint8_t *data, size_t len, size_t) {
    static_cast<std::vector<Bytes> *>(ctx)->emplace_back(data, data + len);
    return false;
}

std::vector<Bytes> decode_pieces(const std::vector<Bytes> &pieces, int skip = -1) {
    link_frame_decoder_t d;
    link_frame_decoder_init(&d, nullptr, LINK_MAX_ENVELOPE);
    std::vector<Bytes> out;
    for (size_t i = 0; i < pieces.size(); i++)
        if ((int)i != skip) link_frame_decoder_feed(&d, pieces[i].data(), pieces[i].size(), collect, &out);
    link_frame_decoder_free(&d);
    return out;
}

struct Ble {
    link_ble_t b;
    Budget budget;
    link_alloc_t alloc;
    Bytes ring;
    explicit Ble(size_t ring_size = 4096) : ring(ring_size) {
        alloc = {&budget, budget_grow, budget_release};
        link_ble_init(&b, &alloc, ring.data(), ring.size());
    }
    ~Ble() {
        link_ble_free(&b);
        CHECK_EQ(budget.used.load(), 0L);  // every received byte was given back
    }
};

// ---- RX: random pieces, MTUs ----------------------------------------------------------------------------------------

void rx_random_pieces() {
    for (size_t mtu : {23u, 247u, 256u}) {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        std::vector<Bytes> sent;
        Bytes stream;
        for (uint32_t i = 0; i < 60; i++) {
            size_t len = i == 7 ? LINK_MAX_ENVELOPE : i == 8 ? 0 : rnd(1, 1500);  // a maximum one and an empty one
            sent.push_back(payload(len, i));
            Bytes f = frame_of(sent.back());
            stream.insert(stream.end(), f.begin(), f.end());
        }
        // Pieces of any size up to MTU - 3, also across frame boundaries; loop() polls now and then.
        for (size_t at = 0; at < stream.size();) {
            size_t n = std::min(rnd(1, mtu - 3), stream.size() - at);
            link_ble_rx(&ble.b, stream.data() + at, n);
            at += n;
            if (rnd(0, 3) == 0) poll_all(&ble.b, loop);
        }
        poll_all(&ble.b, loop);
        CHECK_EQ(loop.envelopes.size(), sent.size());
        CHECK(loop.envelopes == sent);
        CHECK_EQ(ble.b.rx_dropped, 0u);
        CHECK(loop.events == std::vector<std::string>{"up"});
    }
}

// ---- TX: pieces of MTU - 3, never across frames, retries --------------------------------------------------------------

void tx_pieces() {
    for (size_t mtu : {23u, 247u, 256u}) {
        Ble ble(8192);
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Host host;
        host.busy_every = 3;  // the stack has no buffer every third time: the same piece goes again
        std::vector<Bytes> sent;
        for (uint32_t i = 0; i < 200; i++) {
            Bytes env = payload(i % 50 == 0 ? LINK_BLE_MAX_ENVELOPE : rnd(0, 120), i);
            if (link_ble_send(&ble.b, env.data(), env.size())) sent.push_back(env);
            if (rnd(0, 2) == 0) link_ble_pump(&ble.b, mtu, rnd(1, 6), host_piece, &host);
        }
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, mtu, 4, host_piece, &host);
        CHECK(sent.size() > 100);
        CHECK(ble.b.tx_busy > 0);
        size_t biggest = 0;
        bool within_frames = true;
        for (const Bytes &p : host.pieces) {
            biggest = std::max(biggest, p.size());
            for (size_t i = 1; i + 1 < p.size(); i++) within_frames &= p[i] != 0;  // 0x00 only at a frame's edges
        }
        CHECK_EQ(biggest, mtu - 3);
        CHECK(within_frames);
        CHECK(decode_pieces(host.pieces) == sent);

        // A lost piece costs exactly the frame it belongs to.
        for (int round = 0; round < 40; round++) {
            int skip = (int)rnd(0, host.pieces.size() - 1);
            std::vector<Bytes> got = decode_pieces(host.pieces, skip);
            CHECK_EQ(got.size(), sent.size() - 1);
            // Exactly one of the sent envelopes is missing; the rest arrive in order.
            size_t i = 0, missing = 0;
            for (const Bytes &e : sent) {
                if (i < got.size() && got[i] == e) i++;
                else missing++;
            }
            CHECK_EQ(missing, 1u);
        }
    }
    // MTU below the ATT minimum is treated as 23.
    Ble ble;
    Loop loop;
    link_ble_open(&ble.b);
    poll_all(&ble.b, loop);
    Host host;
    Bytes env = payload(100, 1);
    CHECK(link_ble_send(&ble.b, env.data(), env.size()));
    while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 5, 4, host_piece, &host);
    CHECK_EQ(host.pieces[0].size(), 20u);
}

// A refused piece costs its frame only, and the stream goes on.
void tx_failed_piece() {
    Ble ble;
    Loop loop;
    link_ble_open(&ble.b);
    poll_all(&ble.b, loop);
    Host host;
    host.fail_piece = 7;  // inside the second frame (each frame has 6 pieces of 20 bytes at MTU 23)
    std::vector<Bytes> sent;
    for (uint32_t i = 0; i < 4; i++) {
        sent.push_back(payload(100, i));
        CHECK(link_ble_send(&ble.b, sent.back().data(), sent.back().size()));
    }
    while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 23, 4, host_piece, &host);
    std::vector<Bytes> got = decode_pieces(host.pieces);
    CHECK_EQ(ble.b.tx_failed, 1u);
    CHECK(got == (std::vector<Bytes>{sent[0], sent[2], sent[3]}));
}

// Large envelopes (link_ble_send_owned): framed piece by piece while they are sent, in order with the small ones, also
// when the stack is busy or a piece fails; dropped (and freed) when the connection ends.
void tx_large() {
    for (size_t mtu : {23u, 185u, 247u}) {
        Ble ble(4096);
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Host host;
        host.busy_every = 4;
        std::vector<Bytes> sent;
        for (uint32_t i = 0; i < 30; i++) {
            Bytes env = payload(i % 3 == 1 ? (i == 4 ? LINK_MAX_ENVELOPE : rnd(600, 9000)) : rnd(0, 200), i);
            if (env.size() > LINK_BLE_MAX_ENVELOPE) {
                auto *copy = static_cast<uint8_t *>(std::malloc(env.size()));
                std::memcpy(copy, env.data(), env.size());
                if (link_ble_send_owned(&ble.b, copy, env.size())) sent.push_back(env);
            } else if (link_ble_send(&ble.b, env.data(), env.size())) {
                sent.push_back(env);
            }
            link_ble_pump(&ble.b, mtu, rnd(1, 40), host_piece, &host);
        }
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, mtu, 8, host_piece, &host);
        CHECK(sent.size() > 20);
        size_t biggest = 0;
        for (const Bytes &p : host.pieces) biggest = std::max(biggest, p.size());
        CHECK(biggest <= mtu - 3);
        CHECK(decode_pieces(host.pieces) == sent);
    }
    // A failed piece of a large envelope costs that envelope only.
    {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Host host;
        host.fail_piece = 20;
        Bytes small1 = payload(50, 1), big = payload(3000, 2), small2 = payload(60, 3);
        auto *copy = static_cast<uint8_t *>(std::malloc(big.size()));
        std::memcpy(copy, big.data(), big.size());
        CHECK(link_ble_send(&ble.b, small1.data(), small1.size()));
        CHECK(link_ble_send_owned(&ble.b, copy, big.size()));
        CHECK(link_ble_send(&ble.b, small2.data(), small2.size()));
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 23, 4, host_piece, &host);
        CHECK(decode_pieces(host.pieces) == (std::vector<Bytes>{small1, small2}));
    }
    // Too many waiting, too large, or not connected: refused (and freed: ASan would see a leak or a double free).
    {
        Ble ble;
        Loop loop;
        auto big = [] { return static_cast<uint8_t *>(std::calloc(1, 1000)); };
        CHECK(!link_ble_send_owned(&ble.b, big(), 1000));  // not up
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        for (int i = 0; i < LINK_BLE_BIG_MAX; i++) CHECK(link_ble_send_owned(&ble.b, big(), 1000));
        CHECK(!link_ble_send_owned(&ble.b, big(), 1000));
        CHECK(!link_ble_send_owned(&ble.b, big(), LINK_MAX_ENVELOPE + 1));
        Host host;
        link_ble_pump(&ble.b, 23, 3, host_piece, &host);  // the first one is on its way
        link_ble_close(&ble.b);
        poll_all(&ble.b, loop);  // the loop sees "down": everything queued is dropped
        CHECK_EQ(link_ble_tx_queued(&ble.b), 0u);
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Bytes small = payload(30, 9);
        CHECK(link_ble_send(&ble.b, small.data(), small.size()));
        Host fresh;
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 23, 4, host_piece, &fresh);
        CHECK(decode_pieces(fresh.pieces) == std::vector<Bytes>{small});
    }
}

// ---- Full queues ----------------------------------------------------------------------------------------------------

void full_queues() {
    // TX: an envelope is queued whole or not at all; after pumping there is room again.
    {
        Ble ble(1024);
        Loop loop;
        Bytes env = payload(300, 1);
        CHECK(!link_ble_send(&ble.b, env.data(), env.size()));  // transport down
        link_ble_open(&ble.b);
        CHECK(!link_ble_send(&ble.b, env.data(), env.size()));  // the loop side has not seen it yet
        poll_all(&ble.b, loop);
        int queued = 0;
        while (link_ble_send(&ble.b, env.data(), env.size())) queued++;
        CHECK_EQ(queued, 3);  // 3 x (2 + ~308) of 1024
        Bytes too_long = payload(LINK_BLE_MAX_ENVELOPE + 1, 2);
        CHECK(!link_ble_send(&ble.b, too_long.data(), too_long.size()));
        Host host;
        host.busy_every = 1;  // nothing goes
        link_ble_pump(&ble.b, 247, 10, host_piece, &host);
        CHECK(!link_ble_send(&ble.b, env.data(), env.size()));
        host.busy_every = 0;
        link_ble_pump(&ble.b, 247, 2, host_piece, &host);  // the first frame's two pieces
        CHECK(link_ble_send(&ble.b, env.data(), env.size()));
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 247, 4, host_piece, &host);
        CHECK_EQ(decode_pieces(host.pieces).size(), 4u);
    }
    // Inbox: loop() is busy; envelopes beyond LINK_BLE_INBOX are dropped and their memory comes back.
    {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        for (uint32_t i = 0; i < LINK_BLE_INBOX + 3; i++) {
            Bytes f = frame_of(payload(600, i));
            link_ble_rx(&ble.b, f.data(), f.size());
        }
        CHECK_EQ(ble.b.rx_dropped, 3u);
        poll_all(&ble.b, loop);
        CHECK_EQ(loop.envelopes.size(), (size_t)LINK_BLE_INBOX);
        CHECK(loop.envelopes.back() == payload(600, LINK_BLE_INBOX - 1));
        Bytes f = frame_of(payload(10, 99));
        link_ble_rx(&ble.b, f.data(), f.size());
        poll_all(&ble.b, loop);
        CHECK(loop.envelopes.back() == payload(10, 99));
    }
    // The receive budget is full: the frame is lost, nothing else.
    {
        Ble ble;
        ble.budget.limit = 2048;
        Loop loop;
        link_ble_open(&ble.b);
        Bytes big = frame_of(payload(5000, 1)), small = frame_of(payload(50, 2));
        link_ble_rx(&ble.b, big.data(), big.size());
        link_ble_rx(&ble.b, small.data(), small.size());
        poll_all(&ble.b, loop);
        CHECK(loop.envelopes == std::vector<Bytes>{payload(50, 2)});
        CHECK_EQ(ble.b.decoder.no_memory, 1u);
    }
}

// ---- Reconnects and generations ---------------------------------------------------------------------------------------

struct Nested {
    Ble *ble;
    std::vector<std::string> log;
    bool reconnected;
} g_nested;

void nested_transport(void *, bool up) { g_nested.log.push_back(up ? "up" : "down"); }

void nested_envelope(void *, const uint8_t *d, size_t) {
    uint32_t tag;
    std::memcpy(&tag, d, 4);
    g_nested.log.push_back("env" + std::to_string(tag));
    if (g_nested.reconnected) return;
    g_nested.reconnected = true;  // on the BLE task, in the middle of the loop task's poll
    link_ble_close(&g_nested.ble->b);
    link_ble_open(&g_nested.ble->b);
    Bytes f = frame_of(payload(30, 3));
    link_ble_rx(&g_nested.ble->b, f.data(), f.size());
}

void reconnects() {
    // RX: half a frame, then the connection ends: the next connection starts clean (and the half frame's memory is
    // returned at once, not when the next frame comes).
    {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Bytes f = frame_of(payload(3000, 1));
        link_ble_rx(&ble.b, f.data(), f.size() / 2);
        CHECK(ble.budget.used.load() > 0);
        link_ble_close(&ble.b);
        CHECK_EQ(ble.budget.used.load(), 0L);
        link_ble_rx(&ble.b, f.data() + f.size() / 2, 50);  // closed: ignored
        CHECK_EQ(ble.b.rx_ignored, 1u);
        link_ble_open(&ble.b);
        Bytes g = frame_of(payload(40, 2));
        link_ble_rx(&ble.b, f.data() + f.size() / 2 + 50, f.size() - f.size() / 2 - 50);  // the rest: garbage now
        link_ble_rx(&ble.b, g.data(), g.size());
        poll_all(&ble.b, loop);
        CHECK(loop.envelopes == std::vector<Bytes>{payload(40, 2)});
        CHECK(loop.events == (std::vector<std::string>{"up", "down", "up"}));
    }
    // Fast reconnect before loop() looked: envelopes of the old connection are dropped, down comes before up.
    {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Bytes old1 = frame_of(payload(30, 1)), new1 = frame_of(payload(30, 2));
        link_ble_rx(&ble.b, old1.data(), old1.size());
        link_ble_close(&ble.b);
        link_ble_open(&ble.b);
        link_ble_rx(&ble.b, new1.data(), new1.size());
        poll_all(&ble.b, loop);
        CHECK(loop.envelopes == std::vector<Bytes>{payload(30, 2)});
        CHECK_EQ(ble.b.stale, 1u);
        CHECK(loop.events == (std::vector<std::string>{"up", "down", "up"}));
        // Closed and opened twice more, then closed: one down, nothing else.
        link_ble_close(&ble.b);
        link_ble_open(&ble.b);
        link_ble_close(&ble.b);
        link_ble_open(&ble.b);
        link_ble_close(&ble.b);
        poll_all(&ble.b, loop);
        CHECK(loop.events == (std::vector<std::string>{"up", "down", "up", "down"}));
    }
    // The BLE side reconnects while loop() hands out envelopes: the old connection's envelopes still go to the old
    // session, the first one of the new connection makes the loop side sync (down, up) before it is delivered.
    {
        Ble ble;
        g_nested = {&ble, {}, false};
        link_ble_open(&ble.b);
        for (uint32_t tag : {1u, 2u}) {
            Bytes f = frame_of(payload(30, tag));
            link_ble_rx(&ble.b, f.data(), f.size());
        }
        const link_ble_sink_t s = {nullptr, nested_transport, nested_envelope};
        link_ble_poll(&ble.b, 10, &s);
        CHECK(g_nested.log == (std::vector<std::string>{"up", "env1", "env2", "down", "up", "env3"}));
        CHECK_EQ(ble.b.stale, 0u);
    }
    // TX: frames queued for one connection never go out on the next; a half-sent frame is not continued.
    {
        Ble ble;
        Loop loop;
        link_ble_open(&ble.b);
        poll_all(&ble.b, loop);
        Host host;
        Bytes a = payload(200, 1), b = payload(20, 2);
        CHECK(link_ble_send(&ble.b, a.data(), a.size()));
        CHECK(link_ble_send(&ble.b, b.data(), b.size()));
        link_ble_pump(&ble.b, 23, 3, host_piece, &host);
        CHECK_EQ(host.pieces.size(), 3u);
        link_ble_close(&ble.b);
        link_ble_open(&ble.b);
        // Not polled yet: the pump sees the change and sends nothing.
        CHECK_EQ(link_ble_pump(&ble.b, 23, 10, host_piece, &host), 0u);
        poll_all(&ble.b, loop);
        CHECK_EQ(link_ble_tx_queued(&ble.b), 0u);
        Host fresh;
        Bytes c = payload(20, 3);
        CHECK(link_ble_send(&ble.b, c.data(), c.size()));
        while (link_ble_tx_queued(&ble.b)) link_ble_pump(&ble.b, 23, 4, host_piece, &fresh);
        CHECK(decode_pieces(fresh.pieces) == std::vector<Bytes>{c});
    }
}

// ---- Two threads ------------------------------------------------------------------------------------------------------

// The BLE side on one thread (connections with frames in random pieces), the loop side on another. Envelopes of a
// connection arrive in order, never twice, never after a later connection's, and all memory comes back.
void two_threads() {
    Ble ble;
    std::atomic<bool> done{false};
    std::thread producer([&] {
        std::mt19937 rng(7);
        for (uint32_t conn = 1; conn <= 300; conn++) {
            link_ble_open(&ble.b);
            for (uint32_t i = 0; i < 20; i++) {
                Bytes env(8 + rng() % 300, 0x55);
                std::memcpy(env.data(), &conn, 4);
                std::memcpy(env.data() + 4, &i, 4);
                Bytes f = frame_of(env);
                for (size_t at = 0; at < f.size();) {
                    size_t n = std::min<size_t>(1 + rng() % 244, f.size() - at);
                    link_ble_rx(&ble.b, f.data() + at, n);
                    at += n;
                }
                if (rng() % 8 == 0) std::this_thread::yield();
            }
            link_ble_close(&ble.b);
            if (rng() % 2) std::this_thread::yield();  // sometimes the next connection follows at once
        }
        done = true;
    });
    Loop loop;
    uint32_t last_conn = 0, last_i = 0, delivered = 0;
    bool ordered = true;
    const link_ble_sink_t s = sink_of(loop);
    while (!done || ble.b.inbox_tail != __atomic_load_n(&ble.b.inbox_head, __ATOMIC_ACQUIRE)) {
        link_ble_poll(&ble.b, 4, &s);
        for (const Bytes &e : loop.envelopes) {
            uint32_t conn, i;
            std::memcpy(&conn, e.data(), 4);
            std::memcpy(&i, e.data() + 4, 4);
            if (conn < last_conn || (conn == last_conn && i <= last_i)) ordered = false;
            last_conn = conn;
            last_i = i;
            delivered++;
        }
        loop.envelopes.clear();
    }
    producer.join();
    link_ble_poll(&ble.b, 100, &s);
    CHECK(ordered);
    CHECK(delivered > 0);
    CHECK_EQ(delivered + ble.b.stale + ble.b.rx_dropped, 300u * 20u);
    bool alternating = true;
    for (size_t i = 0; i < loop.events.size(); i++) alternating &= loop.events[i] == (i % 2 ? "down" : "up");
    CHECK(alternating);
    CHECK(!loop.events.empty() && loop.events.back() == "down");
}

// ---- The link manager over Bluetooth -----------------------------------------------------------------------------------

using Env = deckpult_v0_Envelope;

struct World {
    link_manager_t m;
    Ble ble;
    Loop ble_loop;
    Host ble_host;
    std::vector<std::pair<link_id_t, Env>> out;
    std::vector<deckpult_v0_WifiConfig> configs;
    int lost_calls = 0;
    uint32_t now = 1000;
    uint32_t host_seq[LINK_COUNT] = {};
};

World *g_w;

void record(link_id_t link, const uint8_t *data, size_t len) {
    Env e = deckpult_v0_Envelope_init_zero;
    pb_istream_t is = pb_istream_from_buffer(data, len);
    CHECK(pb_decode(&is, deckpult_v0_Envelope_fields, &e));
    g_w->out.push_back({link, e});
}

bool io_send(void *, link_id_t link, const uint8_t *data, size_t len) {
    if (link == LINK_BLE) return link_ble_send(&g_w->ble.b, data, len);
    record(link, data, len);
    return true;
}

bool io_deck_message(void *, const Env *, deckpult_v0_Error *) { return true; }
void io_deck_link_lost(void *) { g_w->lost_calls++; }

bool io_wifi_config(void *, const deckpult_v0_WifiConfig *c, deckpult_v0_Error *error) {
    if (!wifi_config_check(c, error)) return false;
    g_w->configs.push_back(*c);
    return true;
}

void w_transport(void *, bool up) {
    g_w->ble_loop.events.push_back(up ? "up" : "down");
    if (up) link_manager_up(&g_w->m, LINK_BLE, g_w->now);
    else link_manager_down(&g_w->m, LINK_BLE);
}

void w_envelope(void *, const uint8_t *data, size_t len) { link_manager_receive(&g_w->m, LINK_BLE, data, len, g_w->now); }

// main.cpp: links_loop() then ble_link_pump(); the host app decodes the notifications.
void w_loop(World &w) {
    const link_ble_sink_t s = {&w, w_transport, w_envelope};
    link_ble_poll(&w.ble.b, 8, &s);
    while (link_ble_tx_queued(&w.ble.b)) {
        size_t before = w.ble_host.pieces.size();
        link_ble_pump(&w.ble.b, 185, 4, host_piece, &w.ble_host);
        if (w.ble_host.pieces.size() == before) break;
    }
    for (const Bytes &e : decode_pieces(w.ble_host.pieces)) record(LINK_BLE, e.data(), e.size());
    w.ble_host.pieces.clear();
}

void host_send(World &w, link_id_t link, Env e, uint32_t seq = 0) {
    e.seq = seq ? seq : ++w.host_seq[link];
    w.host_seq[link] = e.seq;
    Bytes buf(LINK_MAX_ENVELOPE);
    pb_ostream_t os = pb_ostream_from_buffer(buf.data(), buf.size());
    CHECK(pb_encode(&os, deckpult_v0_Envelope_fields, &e));
    buf.resize(os.bytes_written);
    if (link == LINK_BLE) {
        Bytes f = frame_of(buf);
        for (size_t at = 0; at < f.size(); at += 182) link_ble_rx(&w.ble.b, f.data() + at, std::min<size_t>(182, f.size() - at));
        w_loop(w);
    } else {
        link_manager_receive(&w.m, link, buf.data(), buf.size(), w.now);
    }
}

Env ping(uint64_t t) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_ping_tag;
    e.body.ping.timestamp_ms = t;
    return e;
}

Env hello_ack(const char *host_id) {
    Env e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_hello_ack_tag;
    e.body.hello_ack.protocol_version = deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT;
    std::snprintf(e.body.hello_ack.host_id, sizeof(e.body.hello_ack.host_id), "%s", host_id);
    std::snprintf(e.body.hello_ack.host_name, sizeof(e.body.hello_ack.host_name), "Mac");
    return e;
}

// USB and Bluetooth: the transport is up already, the host opens with Ping seq 1. Wi-Fi: the deck says Hello first.
void open_session(World &w, link_id_t link) {
    if (link == LINK_WIFI) {
        link_manager_up(&w.m, LINK_WIFI, w.now);
        w.host_seq[LINK_WIFI] = 0;
    } else {
        w.host_seq[link] = 0;
        host_send(w, link, ping(1), 1);
    }
    host_send(w, link, hello_ack("host-a"));
}

size_t count(World &w, link_id_t link, pb_size_t tag) {
    size_t n = 0;
    for (auto &[l, e] : w.out) n += l == link && e.which_body == tag;
    return n;
}

void key(World &w) {
    deckpult_v0_KeyEvent k = deckpult_v0_KeyEvent_init_zero;
    std::snprintf(k.page_id, sizeof(k.page_id), "main");
    std::snprintf(k.key_id, sizeof(k.key_id), "k1");
    link_manager_send_key_event(&w.m, &k);
    w_loop(w);
}

void manager_over_ble() {
    World w;
    g_w = &w;
    link_device_info_t info = {};
    const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
    link_device_id(mac, info.device_id, sizeof(info.device_id));
    info.capabilities.ble = info.capabilities.wifi = info.capabilities.usb_hid = true;
    link_manager_io_t io = {&w, io_send, nullptr, io_deck_message, io_deck_link_lost, io_wifi_config, nullptr, nullptr, nullptr, nullptr, nullptr,
                            nullptr, nullptr, nullptr};
    link_manager_init(&w.m, &info, &io);

    // Bluetooth opens like USB: subscribed = listening; Ping seq 1 -> Hello (not Pong), HelloAck -> WifiStatus.
    link_ble_open(&w.ble.b);
    w_loop(w);
    CHECK_EQ(w.m.links[LINK_BLE].state, LINK_SESSION_LISTENING);
    host_send(w, LINK_BLE, ping(1), 2);  // not seq 1: ignored
    CHECK(w.out.empty());
    open_session(w, LINK_BLE);
    CHECK_EQ(count(w, LINK_BLE, deckpult_v0_Envelope_hello_tag), 1u);
    CHECK_EQ(count(w, LINK_BLE, deckpult_v0_Envelope_pong_tag), 0u);
    CHECK_EQ(count(w, LINK_BLE, deckpult_v0_Envelope_wifi_status_tag), 1u);
    CHECK(w.out[0].second.body.hello.transport == deckpult_v0_Transport_TRANSPORT_BLE);
    CHECK(link_manager_ready(&w.m, LINK_BLE));

    // WifiConfig over Bluetooth is accepted (and a wrong key refused with Error).
    Env cfg = deckpult_v0_Envelope_init_zero;
    cfg.which_body = deckpult_v0_Envelope_wifi_config_tag;
    std::snprintf(cfg.body.wifi_config.ssid, sizeof(cfg.body.wifi_config.ssid), "Net");
    std::snprintf(cfg.body.wifi_config.host_id, sizeof(cfg.body.wifi_config.host_id), "host-a");
    cfg.body.wifi_config.port = 5000;
    cfg.body.wifi_config.link_key.size = 32;
    host_send(w, LINK_BLE, cfg);
    CHECK_EQ(w.configs.size(), 1u);
    cfg.body.wifi_config.link_key.size = 5;
    host_send(w, LINK_BLE, cfg);
    CHECK_EQ(w.configs.size(), 1u);
    CHECK_EQ(count(w, LINK_BLE, deckpult_v0_Envelope_error_tag), 1u);

    // Failover USB -> Bluetooth -> Wi-Fi: key events on the best link, once each.
    link_manager_up(&w.m, LINK_USB, w.now);
    open_session(w, LINK_USB);
    open_session(w, LINK_WIFI);
    w.out.clear();
    key(w);
    CHECK_EQ(count(w, LINK_USB, deckpult_v0_Envelope_key_event_tag), 1u);
    link_manager_down(&w.m, LINK_USB);
    key(w);
    CHECK_EQ(count(w, LINK_BLE, deckpult_v0_Envelope_key_event_tag), 1u);
    link_ble_close(&w.ble.b);
    w_loop(w);
    key(w);
    CHECK_EQ(count(w, LINK_WIFI, deckpult_v0_Envelope_key_event_tag), 1u);
    CHECK_EQ(w.out.size(), 3u);

    // An upload over Bluetooth, then a fast reconnect: the staged pages are discarded, down before up.
    link_ble_open(&w.ble.b);
    w_loop(w);
    open_session(w, LINK_BLE);
    Env begin = deckpult_v0_Envelope_init_zero;
    begin.which_body = deckpult_v0_Envelope_layout_begin_tag;
    host_send(w, LINK_BLE, begin);
    CHECK_EQ(w.m.upload_link, (int)LINK_BLE);
    w.ble_loop.events.clear();
    link_ble_close(&w.ble.b);
    link_ble_open(&w.ble.b);
    w_loop(w);
    CHECK(w.ble_loop.events == (std::vector<std::string>{"down", "up"}));
    CHECK_EQ(w.lost_calls, 1);
    CHECK_EQ(w.m.upload_link, -1);
    CHECK_EQ(w.m.links[LINK_BLE].state, LINK_SESSION_LISTENING);
    CHECK(!link_manager_ready(&w.m, LINK_BLE));
    for (auto &[l, e] : w.out) pb_release(deckpult_v0_Envelope_fields, &e);
}

}  // namespace

int main() {
    g_print_log = std::getenv("LINK_TEST_LOG") != nullptr;  // quiet unless asked
    rx_random_pieces();
    tx_pieces();
    tx_failed_piece();
    tx_large();
    full_queues();
    reconnects();
    two_threads();
    manager_over_ble();
    return test_summary("link_ble");
}
