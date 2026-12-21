// USB frame codec (firmware/src/link/link_frame.c): the golden frames and stream of tests/link-vectors.json, then
// what a serial port really delivers: bytes one at a time, log text and garbage between frames, frames cut short,
// corrupt CRCs, pieces longer than the limit (nothing may be allocated for them), and memory running out. The streaming
// frame writer (large envelopes) must give exactly the bytes of link_frame_encode, however it is cut into pieces.
// Usage: link_frame_test <tests/link-vectors.json>
#include "link/link_frame.h"

#include "link_test_util.h"

namespace {

struct Collected {
    std::vector<std::vector<uint8_t>> envelopes;
    bool keep = false;  // take the buffers (as the firmware does) instead of letting the decoder reuse them
    link_alloc_t alloc{};
};

bool collect(void *ctx, uint8_t *data, size_t len, size_t capacity) {
    auto *c = static_cast<Collected *>(ctx);
    c->envelopes.emplace_back(data, data + len);
    if (c->keep) link_alloc_release(&c->alloc, data, capacity);  // pretend the loop took it and is done with it
    return c->keep;
}

std::vector<std::vector<uint8_t>> decode(const std::vector<uint8_t> &bytes, size_t chunk = SIZE_MAX,
                                         link_frame_decoder_t *out_state = nullptr, bool keep = false) {
    link_frame_decoder_t d;
    link_frame_decoder_init(&d, nullptr, LINK_MAX_ENVELOPE);
    Collected c;
    c.keep = keep;
    for (size_t i = 0; i < bytes.size(); i += chunk) {
        size_t n = std::min(chunk, bytes.size() - i);
        link_frame_decoder_feed(&d, bytes.data() + i, n, collect, &c);
    }
    if (out_state) *out_state = d;
    else link_frame_decoder_free(&d);
    return c.envelopes;
}

std::vector<uint8_t> encode(const std::vector<uint8_t> &envelope) {
    std::vector<uint8_t> out(link_frame_max_size(envelope.size()));
    size_t n = link_frame_encode(envelope.data(), envelope.size(), out.data(), out.size());
    out.resize(n);
    return out;
}

void golden(const nlohmann::json &v) {
    for (const auto &f : v["usb"]["frames"]) {
        std::string name = f["name"];
        auto payload = unhex(f["payload"]);
        auto frame = unhex(f["frame"]);
        auto encoded = encode(payload);
        if (hex(encoded) != hex(frame)) std::printf("  frame %s differs\n", name.c_str());
        CHECK_EQ(hex(encoded), hex(frame));
        CHECK(encoded.size() <= link_frame_max_size(payload.size()));
        auto decoded = decode(frame);
        CHECK_EQ(decoded.size(), (size_t)1);
        if (!decoded.empty()) CHECK_EQ(hex(decoded[0]), hex(payload));
        // One byte at a time gives the same.
        decoded = decode(frame, 1);
        CHECK_EQ(decoded.size(), (size_t)1);
        if (!decoded.empty()) CHECK_EQ(hex(decoded[0]), hex(payload));
    }
    // The stream: log lines, frames sharing a zero byte, a piece that is not COBS.
    auto stream = unhex(v["usb"]["stream"]["bytes"]);
    std::vector<std::string> want;
    for (const auto &e : v["usb"]["stream"]["envelopes"]) want.push_back(e);
    for (size_t chunk : {SIZE_MAX, (size_t)1, (size_t)3, (size_t)7, (size_t)64}) {
        link_frame_decoder_t d;
        auto got = decode(stream, chunk, &d);
        CHECK_EQ(got.size(), want.size());
        for (size_t i = 0; i < got.size() && i < want.size(); i++) CHECK_EQ(hex(got[i]), want[i]);
        CHECK(d.text >= 3);  // two log lines and the bad piece "0501"
        link_frame_decoder_free(&d);
    }
}

void garbage_and_truncation() {
    std::vector<uint8_t> ping = unhex("08021001620708fbd4a091a834");
    auto frame = encode(ping);

    // Text without any zero byte, then a frame: the frame's leading zero ends the text.
    std::vector<uint8_t> bytes;
    std::string text = "E (1234) something: noise without a newline \xff\xfe\x01";
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.insert(bytes.end(), frame.begin(), frame.end());
    auto got = decode(bytes);
    CHECK_EQ(got.size(), (size_t)1);

    // A frame cut short (cable pulled, chip reset) followed by a whole one: only the whole one counts.
    for (size_t cut = 1; cut < frame.size() - 1; cut++) {
        std::vector<uint8_t> s(frame.begin(), frame.begin() + (long)cut);
        s.insert(s.end(), frame.begin(), frame.end());
        got = decode(s);
        CHECK_EQ(got.size(), (size_t)1);
        if (!got.empty()) CHECK_EQ(hex(got[0]), hex(ping));
    }

    // Every single-bit flip inside the frame is refused (CRC or COBS), and the next frame still decodes.
    int accepted = 0;
    for (size_t i = 1; i + 1 < frame.size(); i++) {
        for (int bit = 0; bit < 8; bit++) {
            auto bad = frame;
            bad[i] ^= (uint8_t)(1u << bit);
            std::vector<uint8_t> s = bad;
            s.insert(s.end(), frame.begin(), frame.end());
            got = decode(s);
            bool garbled_first = got.size() == 2 || (got.size() == 1 && hex(got[0]) != hex(ping));
            if (garbled_first) accepted++;
            CHECK(!got.empty() && hex(got.back()) == hex(ping));
        }
    }
    CHECK_EQ(accepted, 0);

    // Pseudo-random garbage with frames sprinkled in: every frame arrives, nothing crashes (ASan).
    uint32_t seed = 12345;
    auto rnd = [&] { return seed = seed * 1103515245u + 12345u, (seed >> 16) & 0xFF; };
    std::vector<uint8_t> noisy;
    int frames = 0;
    for (int round = 0; round < 200; round++) {
        int n = (int)rnd() % 40;
        for (int i = 0; i < n; i++) noisy.push_back((uint8_t)rnd());
        noisy.push_back(0);  // garbage ends; a sender always starts a frame with a zero byte
        noisy.insert(noisy.end(), frame.begin(), frame.end());
        frames++;
    }
    got = decode(noisy, 5);
    CHECK((int)got.size() >= frames);  // random bytes may form a valid frame (with a matching CRC) only by chance
    int pings = 0;
    for (const auto &g : got) pings += hex(g) == hex(ping);
    CHECK_EQ(pings, frames);
}

// An allocator that records the largest buffer ever asked for.
struct Watch {
    size_t largest = 0, live = 0, budget = SIZE_MAX;
    size_t peak = 0;  // live bytes during a realloc, the old block included
};
void *watch_grow(void *ctx, void *p, size_t old_size, size_t new_size) {
    auto *w = static_cast<Watch *>(ctx);
    if (w->live - old_size + new_size > w->budget) return nullptr;
    w->peak = std::max(w->peak, w->live + new_size);
    void *q = std::realloc(p, new_size);
    if (!q) return nullptr;
    w->live = w->live - old_size + new_size;
    w->largest = std::max(w->largest, new_size);
    return q;
}
void watch_release(void *ctx, void *p, size_t size) {
    auto *w = static_cast<Watch *>(ctx);
    w->live -= size;
    std::free(p);
}

void size_limit() {
    Watch w;
    link_alloc_t alloc = {&w, watch_grow, watch_release};

    // The largest envelope allowed passes; one byte more is dropped, and the decoder never holds more than the limit.
    for (size_t len : {(size_t)LINK_MAX_ENVELOPE, (size_t)LINK_MAX_ENVELOPE + 1}) {
        std::vector<uint8_t> env(len);
        for (size_t i = 0; i < len; i++) env[i] = (uint8_t)(i * 7);  // includes zeros
        std::vector<uint8_t> out(link_frame_max_size(len) + 16);
        size_t n = link_frame_encode(env.data(), len, out.data(), out.size());
        if (len > LINK_MAX_ENVELOPE) {
            CHECK_EQ(n, (size_t)0);  // the encoder refuses it too; build it by hand
            std::vector<uint8_t> body = env;
            uint32_t crc = link_crc32(env.data(), len);
            for (int i = 0; i < 4; i++) body.push_back((uint8_t)(crc >> (8 * i)));
            out.clear();
            out.push_back(0);
            size_t code_at = out.size();
            out.push_back(1);
            for (uint8_t b : body) {
                if (b == 0) {
                    code_at = out.size();
                    out.push_back(1);
                    continue;
                }
                out.push_back(b);
                if (++out[code_at] == 0xFF) {
                    code_at = out.size();
                    out.push_back(1);
                }
            }
            out.push_back(0);
            n = out.size();
        }
        link_frame_decoder_t d;
        link_frame_decoder_init(&d, &alloc, LINK_MAX_ENVELOPE);
        Collected c;
        link_frame_decoder_feed(&d, out.data(), n, collect, &c);
        CHECK_EQ(c.envelopes.size(), (size_t)(len <= LINK_MAX_ENVELOPE ? 1 : 0));
        if (len > LINK_MAX_ENVELOPE) CHECK_EQ(d.too_long, 1u);
        CHECK(w.largest <= LINK_MAX_ENVELOPE + LINK_CRC_SIZE);
        // Growth: 256 ... 8 KB, then straight to the maximum, so a realloc never holds 16 + 32 KB or 32 + 33 KB.
        CHECK(w.peak <= 8192 + LINK_MAX_ENVELOPE + LINK_CRC_SIZE);
        // The decoder still works afterwards.
        auto ping = encode(unhex("08021001620708fbd4a091a834"));
        link_frame_decoder_feed(&d, ping.data(), ping.size(), collect, &c);
        CHECK_EQ(c.envelopes.size(), (size_t)(len <= LINK_MAX_ENVELOPE ? 2 : 1));
        link_frame_decoder_free(&d);
        CHECK_EQ(w.live, (size_t)0);
    }

    // 1 MB of text without a zero byte: dropped once the limit is reached, buffer never larger than the limit.
    {
        w = Watch();
        link_frame_decoder_t d;
        link_frame_decoder_init(&d, &alloc, LINK_MAX_ENVELOPE);
        std::vector<uint8_t> text(1 << 20, 'x');
        Collected c;
        link_frame_decoder_feed(&d, text.data(), text.size(), collect, &c);
        uint8_t zero = 0;
        link_frame_decoder_feed(&d, &zero, 1, collect, &c);
        CHECK_EQ(c.envelopes.size(), (size_t)0);
        CHECK(w.largest <= LINK_MAX_ENVELOPE + LINK_CRC_SIZE);
        CHECK_EQ(d.too_long, 1u);
        link_frame_decoder_free(&d);
    }

    // Out of memory in the middle of a large frame: that frame is dropped, the next small one arrives.
    {
        w = Watch();
        w.budget = 4096;
        link_frame_decoder_t d;
        link_frame_decoder_init(&d, &alloc, LINK_MAX_ENVELOPE);
        std::vector<uint8_t> big(10000, 0x41);
        auto f = encode(big);
        auto ping = encode(unhex("08021001620708fbd4a091a834"));
        f.insert(f.end(), ping.begin(), ping.end());
        Collected c;
        link_frame_decoder_feed(&d, f.data(), f.size(), collect, &c);
        CHECK_EQ(c.envelopes.size(), (size_t)1);
        CHECK_EQ(d.no_memory, 1u);
        link_frame_decoder_free(&d);
        CHECK_EQ(w.live, (size_t)0);
    }

    // Buffers taken by the receiver (as the firmware's USB task does) are released by it; the decoder makes new ones.
    {
        w = Watch();
        link_frame_decoder_t d;
        link_frame_decoder_init(&d, &alloc, LINK_MAX_ENVELOPE);
        Collected c;
        c.keep = true;
        c.alloc = alloc;
        auto ping = encode(unhex("08021001620708fbd4a091a834"));
        for (int i = 0; i < 3; i++) link_frame_decoder_feed(&d, ping.data(), ping.size(), collect, &c);
        CHECK_EQ(c.envelopes.size(), (size_t)3);
        link_frame_decoder_free(&d);
        CHECK_EQ(w.live, (size_t)0);
    }
}

// The streaming writer against the one-shot encoder: zero runs at the start and end, non-zero runs around the COBS
// block length of 254, random data up to LINK_MAX_ENVELOPE, pieces of 1 byte to more than the frame.
void streaming_writer() {
    std::printf("streaming writer\n");
    std::vector<std::vector<uint8_t>> cases = {{}, {0}, {0, 0}, {1}, {0, 1, 0}};
    for (size_t run : {253u, 254u, 255u, 508u, 509u, 1000u}) {
        cases.push_back(std::vector<uint8_t>(run, 0x41));
        std::vector<uint8_t> v(run, 0x42);
        v.push_back(0);
        cases.push_back(v);
        v.insert(v.begin(), 0);
        cases.push_back(v);
    }
    uint32_t seed = 12345;
    auto rnd = [&] { return seed = seed * 1103515245u + 12345u, (seed >> 16) & 0x7FFF; };
    for (size_t len : {(size_t)100, (size_t)4096, (size_t)17420, (size_t)LINK_MAX_ENVELOPE}) {
        std::vector<uint8_t> v(len);
        for (auto &b : v) b = (uint8_t)(rnd() % 7 == 0 ? 0 : rnd());  // some zeros
        cases.push_back(v);
        for (auto &b : v) b = (uint8_t)(rnd() % 255 + 1);  // none
        cases.push_back(v);
    }
    for (const auto &env : cases) {
        std::vector<uint8_t> want = encode(env);
        for (size_t piece : {1u, 2u, 3u, 7u, 64u, 254u, 255u, 100000u, 0u}) {  // 0: random sizes
            link_frame_writer_t w;
            link_frame_writer_init(&w, env.data(), env.size());
            std::vector<uint8_t> got;
            uint8_t buf[1024];
            for (;;) {
                size_t max = piece ? std::min<size_t>(piece, sizeof(buf)) : rnd() % 300 + 1;
                size_t n = link_frame_writer_next(&w, buf, max);
                CHECK(n <= max);
                if (!n) break;
                got.insert(got.end(), buf, buf + n);
            }
            CHECK(link_frame_writer_done(&w));
            CHECK(got == want);
            if (got != want) {
                std::printf("  envelope of %zu bytes, pieces of %zu\n", env.size(), piece);
                return;
            }
        }
        auto back = decode(want);  // and the decoder takes it back
        if (!env.empty()) CHECK(back.size() == 1 && back[0] == env);
    }
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::printf("usage: link_frame_test <tests/link-vectors.json>\n");
        return 2;
    }
    auto v = load_vectors(argv[1]);
    golden(v);
    garbage_and_truncation();
    size_limit();
    streaming_writer();
    return test_summary("link_frame");
}
