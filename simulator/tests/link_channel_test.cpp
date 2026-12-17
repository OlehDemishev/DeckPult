// Wi-Fi channel (firmware/src/link/link_channel.c + link_crypto_mbedtls.c): the golden handshake, keys and packets of
// tests/link-vectors.json in both directions, then everything that must end the connection: a wrong host hello,
// tampered or reordered packets, a packet before the keys, a first packet too large to be a HelloAck.
// Usage: link_channel_test <tests/link-vectors.json>
#include "link/link_channel.h"

#include "link_test_util.h"

namespace {

struct Vectors {
    std::string device_id;
    std::vector<uint8_t> key, nonce_d, nonce_h, deck_hello, host_hello, key_d2h, key_h2d;
    nlohmann::json d2h, h2d;
};

Vectors read(const nlohmann::json &j) {
    const auto &w = j["wifi"];
    return {w["deviceId"], unhex(w["linkKey"]), unhex(w["nonceDeck"]), unhex(w["nonceHost"]), unhex(w["deckHello"]),
            unhex(w["hostHello"]), unhex(w["keyDeckToHost"]), unhex(w["keyHostToDeck"]), w["deckToHost"],
            w["hostToDeck"]};
}

void open_channel(const Vectors &v, link_channel_t *c) {
    uint8_t hello[LINK_CHANNEL_DECK_HELLO_MAX];
    size_t n = link_channel_begin(c, v.device_id.c_str(), v.key.data(), v.nonce_d.data(), hello);
    CHECK_EQ(hex(hello, n), hex(v.deck_hello));
    CHECK(c->state == LINK_CHANNEL_WAIT_HOST);
    CHECK(link_channel_host_hello(c, v.host_hello.data(), v.host_hello.size()));
    CHECK(c->state == LINK_CHANNEL_OPEN);
}

void golden(const Vectors &v) {
    uint8_t k[LINK_KEY_SIZE];
    CHECK(link_channel_derive_key(v.key.data(), v.nonce_d.data(), v.nonce_h.data(), v.device_id.c_str(),
                                  "deck-to-host", k));
    CHECK_EQ(hex(k, sizeof(k)), hex(v.key_d2h));
    CHECK(link_channel_derive_key(v.key.data(), v.nonce_d.data(), v.nonce_h.data(), v.device_id.c_str(),
                                  "host-to-deck", k));
    CHECK_EQ(hex(k, sizeof(k)), hex(v.key_h2d));

    link_channel_t c;
    open_channel(v, &c);
    // The link key is not kept once the direction keys exist.
    bool key_wiped = true;
    for (uint8_t b : c.link_key) key_wiped &= b == 0;
    CHECK(key_wiped);

    // Deck to host: sealing the envelopes in order gives exactly the golden packets.
    for (const auto &p : v.d2h) {
        auto env = unhex(p["envelope"]);
        std::vector<uint8_t> out(env.size() + LINK_TAG_SIZE);
        CHECK_EQ(c.tx_n, p["counter"].get<uint64_t>());
        CHECK(link_channel_seal(&c, env.data(), env.size(), out.data()));
        CHECK_EQ(hex(out), p["packet"].get<std::string>());
    }
    // Host to deck: the golden packets open to the golden envelopes (in place, as the Wi-Fi task does).
    CHECK(!c.authenticated);
    for (const auto &p : v.h2d) {
        auto packet = unhex(p["packet"]);
        size_t len = 0;
        CHECK(link_channel_open(&c, packet.data(), packet.size(), &len));
        CHECK_EQ(hex(packet.data(), len), p["envelope"].get<std::string>());
        CHECK(c.authenticated);
    }
    link_channel_end(&c);
    CHECK(c.tx == nullptr && c.rx == nullptr);
}

void failures(const Vectors &v) {
    link_channel_t c;
    auto first = unhex(v.h2d[0]["packet"]);
    auto second = unhex(v.h2d[1]["packet"]);
    size_t len = 0;

    // Host hello: wrong magic, too short, too long.
    for (int variant = 0; variant < 3; variant++) {
        uint8_t hello[LINK_CHANNEL_DECK_HELLO_MAX];
        link_channel_begin(&c, v.device_id.c_str(), v.key.data(), v.nonce_d.data(), hello);
        auto h = v.host_hello;
        if (variant == 0) h[0] = 'X';
        if (variant == 1) h.pop_back();
        if (variant == 2) h.push_back(0);
        CHECK(!link_channel_host_hello(&c, h.data(), h.size()));
        CHECK(c.state == LINK_CHANNEL_FAILED);
        CHECK(!link_channel_open(&c, first.data(), first.size(), &len));
        link_channel_end(&c);
    }

    // A tampered packet (any byte, tag included) does not open, and the channel stays failed.
    for (size_t i = 0; i < first.size(); i += 7) {
        open_channel(v, &c);
        auto p = first;
        p[i] ^= 0x01;
        CHECK(!link_channel_open(&c, p.data(), p.size(), &len));
        CHECK(c.state == LINK_CHANNEL_FAILED);
        auto ok = first;
        CHECK(!link_channel_open(&c, ok.data(), ok.size(), &len));  // failed is final
        link_channel_end(&c);
    }

    // Reordered or replayed: packet 1 before packet 0, or packet 0 twice.
    open_channel(v, &c);
    {
        auto p = second;
        CHECK(!link_channel_open(&c, p.data(), p.size(), &len));
    }
    link_channel_end(&c);
    open_channel(v, &c);
    {
        auto p = first;
        CHECK(link_channel_open(&c, p.data(), p.size(), &len));
        p = first;
        CHECK(!link_channel_open(&c, p.data(), p.size(), &len));
    }
    link_channel_end(&c);

    // Before authentication only a small first packet is accepted; afterwards the envelope limit applies.
    open_channel(v, &c);
    CHECK_EQ(link_channel_max_packet(&c, 33024), (size_t)LINK_CHANNEL_MAX_FIRST_PACKET);
    {
        std::vector<uint8_t> big(LINK_CHANNEL_MAX_FIRST_PACKET + 1, 0x55);
        CHECK(!link_channel_open(&c, big.data(), big.size(), &len));
    }
    link_channel_end(&c);
    open_channel(v, &c);
    {
        auto p = first;
        CHECK(link_channel_open(&c, p.data(), p.size(), &len));
        CHECK_EQ(link_channel_max_packet(&c, 33024), (size_t)(33024 + LINK_TAG_SIZE));
    }
    link_channel_end(&c);

    // Nothing to seal or open before the keys exist; a packet shorter than a tag never opens.
    link_channel_t idle;
    std::memset(&idle, 0, sizeof(idle));
    uint8_t out[64];
    CHECK(!link_channel_seal(&idle, (const uint8_t *)"x", 1, out));
    open_channel(v, &c);
    {
        uint8_t tiny[LINK_TAG_SIZE - 1] = {0};
        CHECK(!link_channel_open(&c, tiny, sizeof(tiny), &len));
    }
    link_channel_end(&c);

    // A device id that does not fit in one byte of length (or is empty) is refused.
    uint8_t hello[LINK_CHANNEL_DECK_HELLO_MAX];
    CHECK_EQ(link_channel_begin(&c, "", v.key.data(), v.nonce_d.data(), hello), (size_t)0);
    std::string long_id(LINK_DEVICE_ID_MAX + 1, 'a');
    CHECK_EQ(link_channel_begin(&c, long_id.c_str(), v.key.data(), v.nonce_d.data(), hello), (size_t)0);

    // Fresh random nonces differ between connections.
    uint8_t h1[LINK_CHANNEL_DECK_HELLO_MAX], h2[LINK_CHANNEL_DECK_HELLO_MAX];
    size_t n1 = link_channel_begin(&c, v.device_id.c_str(), v.key.data(), nullptr, h1);
    link_channel_end(&c);
    size_t n2 = link_channel_begin(&c, v.device_id.c_str(), v.key.data(), nullptr, h2);
    link_channel_end(&c);
    CHECK(n1 == n2 && std::memcmp(h1, h2, n1) != 0);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::printf("usage: link_channel_test <tests/link-vectors.json>\n");
        return 2;
    }
    Vectors v = read(load_vectors(argv[1]));
    golden(v);
    failures(v);
    return test_summary("link_channel");
}
