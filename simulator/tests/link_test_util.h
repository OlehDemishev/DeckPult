// Helpers for the C++ link tests: checks, hex, the golden vectors, and a deck_log() that keeps every line, so tests
// can check what was (and was not) logged.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

static int g_failures;
static int g_checks;
static std::vector<std::string> g_log;  // every deck_log() line since the start
static bool g_print_log = true;

#define CHECK(cond)                                                \
    do {                                                           \
        g_checks++;                                                \
        if (!(cond)) {                                             \
            g_failures++;                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)
#define CHECK_EQ(a, b)                                                                                  \
    do {                                                                                                \
        g_checks++;                                                                                     \
        auto a_ = (a);                                                                                  \
        auto b_ = (b);                                                                                  \
        if (!(a_ == b_)) {                                                                              \
            g_failures++;                                                                               \
            std::printf("FAIL %s:%d: %s == %s (got %s, wanted %s)\n", __FILE__, __LINE__, #a, #b,      \
                        to_text(a_).c_str(), to_text(b_).c_str());                                      \
        }                                                                                               \
    } while (0)

static inline std::string to_text(const std::string &s) { return "\"" + s + "\""; }
static inline std::string to_text(const char *s) { return to_text(std::string(s ? s : "(null)")); }
template <typename T>
static inline std::string to_text(const T &v) {
    return std::to_string(v);
}

extern "C" void deck_log(const char *fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    g_log.push_back(line);
    if (g_print_log) std::printf("  log: %s\n", line);
}

static inline std::vector<uint8_t> unhex(const std::string &hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back((uint8_t)std::stoul(hex.substr(i, 2), nullptr, 16));
    return out;
}

static inline std::string hex(const uint8_t *data, size_t len) {
    static const char *digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < len; i++) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}
static inline std::string hex(const std::vector<uint8_t> &v) { return hex(v.data(), v.size()); }

static inline nlohmann::json load_vectors(const char *path) {
    std::ifstream in(path);
    if (!in) {
        std::printf("cannot read %s\n", path);
        std::exit(2);
    }
    return nlohmann::json::parse(in);
}

static inline int test_summary(const char *name) {
    std::printf("%s: %d checks, %d failed\n", name, g_checks, g_failures);
    return g_failures ? 1 : 0;
}
