// DeckPult simulator: the firmware's deck core, layout store and UI (firmware/src/deck, firmware/src/ui) for a board
// profile, on the desktop.
//   deckpult-sim --board <id>                       SDL window (if built with DECKPULT_SIM_SDL); the mouse is the finger
//   --screenshot out.png                            render headless, run the script, write a PNG and exit
//   --flash <dir>                                   directory used as the board's flash (default: a temp directory)
//   --layout <file.json>                            upload a layout {layoutId, revision, startPageId, pages: [Page]}
//   --host <file.pb>                                send one encoded Envelope (e.g. a protocol fixture); repeatable
//   --script <file.json>                            taps, host messages, waits, checks, screenshots (README)
//   --test-screen                                   the hardware test screen instead of the deck UI
//   --connect usb|ble                               a computer on that fake link from the start; repeatable
//   --geometry out.json                             headless: write every page's tile rectangles (tests/ui-geometry)
// Sink calls (HID actions, KeyEvents, backlight), HID reports on the fake USB / BLE links and errors for the host are
// printed to stdout, the log to stderr. The HID engine (firmware/src/hid) runs as on the device; scripts connect and
// disconnect the links, show a pairing code and check the reports sent.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>  // mkdtemp
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>  // mkdtemp (macOS)
#include <vector>

#include <nlohmann/json.hpp>

#include "deck/deck_core.h"
#include "hid/hid_engine.h"
#include "hid/hid_link.h"
#include "json_proto.h"
#include "lvgl.h"
#include "pb_decode.h"
#include "png_write.h"
#include "sim_link.h"
#include "ui/deck_curve.h"
#include "ui/deck_presenter.h"
#include "ui/deck_ui.h"
#include "ui/link_ui.h"
#include "hw/hw_logic.h"
#include "ui/test_screen.h"

using nlohmann::json;
namespace fs = std::filesystem;

extern "C" void deck_log(const char *fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    std::fprintf(stderr, "log: %s\n", line);
    sim_link_log_line(line);  // the USB port carries the log too (fake port or --pty)
}

namespace {

deckpult_v0_Capabilities g_caps;  // Hello.capabilities, from the profile

// Reads the fields the UI needs from boards/<id>.json (same checks as firmware/scripts/board_profile.py).
deck_ui_config_t load_profile(const std::string &path, const std::string &board_id) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("board profile not found: " + path);
    json p = json::parse(in);
    auto need = [&](const json::json_pointer &ptr) -> const json & {
        if (!p.contains(ptr)) throw std::runtime_error(path + ": missing '" + ptr.to_string() + "'");
        return p.at(ptr);
    };
    using ptr = json::json_pointer;
    if (need(ptr("/id")) != board_id) throw std::runtime_error(path + ": 'id' does not match the file name");
    const auto &w = need(ptr("/display/width"));
    const auto &h = need(ptr("/display/height"));
    if (!w.is_number_integer() || !h.is_number_integer() || w.get<int>() <= 0 || h.get<int>() <= 0)
        throw std::runtime_error(path + ": display width/height must be positive integers");
    std::string shape = need(ptr("/display/shape")).get<std::string>();
    if (shape != "rect" && shape != "round") throw std::runtime_error(path + ": display.shape must be rect or round");
    std::string cls = need(ptr("/screen_class")).get<std::string>();
    deck_screen_class_t screen_class;
    if (cls == "large") screen_class = DECK_SCREEN_LARGE;
    else if (cls == "medium") screen_class = DECK_SCREEN_MEDIUM;
    else if (cls == "small") screen_class = DECK_SCREEN_SMALL;
    else throw std::runtime_error(path + ": screen_class must be small, medium or large");
    const auto &usb = need(ptr("/capabilities/usb_hid"));
    if (!usb.is_boolean()) throw std::runtime_error(path + ": capabilities.usb_hid must be true or false");
    g_caps = deckpult_v0_Capabilities_init_zero;
    g_caps.usb_hid = usb.get<bool>();
    g_caps.ble = p.value(ptr("/capabilities/ble"), false);
    g_caps.wifi = p.value(ptr("/capabilities/wifi"), false);
    const json &points = p.value(ptr("/touch/points"), json(0));
    g_caps.touch_points = points.is_number_integer() ? points.get<uint32_t>() : 0;
    const json &psram = p.value(ptr("/memory/psram_mb"), json(0));
    g_caps.psram = psram.is_number() && psram.get<double>() > 0;
    g_caps.questions = true;

    deck_ui_config_t cfg{};
    cfg.width = w.get<int32_t>();
    cfg.height = h.get<int32_t>();
    cfg.round = shape == "round";
    cfg.screen_class = screen_class;
    cfg.usb_hid = usb.get<bool>();
    cfg.app_name = DECKPULT_APP_NAME;
    return cfg;
}

// ---- Sinks: print what the firmware would do --------------------------------------------------------------------------

int g_hid_count, g_key_count, g_backlight = -1;
int g_encoder_count;
int g_encoder_turn;  // sum of all steps
std::string g_last_hid;  // actions of the latest HID call, as printed

std::string action_text(const deckpult_v0_HidAction &a) {
    char buf[96];
    switch (a.which_kind) {
        case deckpult_v0_HidAction_hotkey_tag: {
            std::string keys;
            for (pb_size_t i = 0; i < a.kind.hotkey.keycodes_count; i++) {
                std::snprintf(buf, sizeof(buf), "%s0x%02x", i ? "," : "", (unsigned)a.kind.hotkey.keycodes[i]);
                keys += buf;
            }
            std::snprintf(buf, sizeof(buf), "hotkey(mods=0x%02x keys=%s)", (unsigned)a.kind.hotkey.modifiers,
                          keys.c_str());
            return buf;
        }
        case deckpult_v0_HidAction_text_tag: return std::string("text(") + json(a.kind.text ? a.kind.text : "").dump() + ")";
        case deckpult_v0_HidAction_media_tag:
            std::snprintf(buf, sizeof(buf), "media(%d)", (int)a.kind.media);
            return buf;
        default: return "?";
    }
}

// The deck's HID sink: printed, then handed to the HID engine as on the device (hid_link_run).
void run_hid(void *ctx, const char *page_id, const char *key_id, const deckpult_v0_HidAction *actions, pb_size_t count,
             const uint32_t *delays, pb_size_t delays_count) {
    g_hid_count++;
    g_last_hid.clear();
    for (pb_size_t i = 0; i < count; i++) {
        g_last_hid += (i ? " " : "") + action_text(actions[i]);
        if (i < delays_count && delays[i]) g_last_hid += " +" + std::to_string(delays[i]) + "ms";
    }
    std::printf("hid %s/%s: %s\n", page_id, key_id, g_last_hid.c_str());
    hid_link_run(ctx, page_id, key_id, actions, count, delays, delays_count);
}

// ---- Fake USB / BLE links ---------------------------------------------------------------------------------------------
// Reports are recorded as "<link> kb <modifiers> [<keys>]" or "<link> cc <usage>", e.g. "usb kb 08 2c", "ble cc 00cd".

hid_engine_t g_engine;
std::vector<std::string> g_reports;  // since the last {"clearReports": true}
int g_budget[HID_LINK_COUNT] = {-1, -1, -1, -1, -1};  // reports the link still takes, -1 = any ({"busy": {...}})
bool g_usb, g_ble[HID_BLE_LINKS];    // link state the script set
const char *const k_ble_names[HID_BLE_LINKS] = {"ble", "ble2", "ble3"};

std::string report_text(hid_link_t link, const hid_report_t *r) {
    char buf[64];
    std::string out = link == HID_LINK_USB ? "usb" : k_ble_names[link - HID_LINK_BLE];
    if (r->kind == HID_REPORT_CONSUMER) {
        std::snprintf(buf, sizeof(buf), " cc %04x", (unsigned)r->usage);
        return out + buf;
    }
    std::snprintf(buf, sizeof(buf), " kb %02x", (unsigned)r->modifiers);
    out += buf;
    for (int i = 0; i < 6 && r->keys[i]; i++) {
        std::snprintf(buf, sizeof(buf), "%s%02x", i ? "," : " ", (unsigned)r->keys[i]);
        out += buf;
    }
    return out;
}

bool fake_send(void *, hid_link_t link, const hid_report_t *report) {
    if (g_budget[link] == 0) return false;
    if (g_budget[link] > 0) g_budget[link]--;
    g_reports.push_back(report_text(link, report));
    std::printf("report %s\n", g_reports.back().c_str());
    return true;
}

void link_event(link_event_type_t type, uint32_t value = 0) {
    link_event_t ev = {(uint8_t)type, value};
    hid_link_event(&ev);
}

const char *press_name(deckpult_v0_PressType p) {
    switch (p) {
        case deckpult_v0_PressType_PRESS_TYPE_DOWN: return "DOWN";
        case deckpult_v0_PressType_PRESS_TYPE_UP: return "UP";
        case deckpult_v0_PressType_PRESS_TYPE_LONG: return "LONG";
        default: return "?";
    }
}

// As on the device (main.cpp): to the host over the best link; without one the screen says so.
void send_key_event(void *, const deckpult_v0_KeyEvent *e) {
    g_key_count++;
    std::printf("key_event %s/%s %s\n", e->page_id, e->key_id, press_name(e->press));
    if (!sim_link_key_event(e)) link_ui_hint_no_computer();
}

void send_encoder_event(void *, const deckpult_v0_EncoderEvent *e) {
    g_encoder_count++;
    g_encoder_turn += e->delta;
    std::printf("encoder_event %s/%s delta=%ld layer=%u pressed=%d\n", e->page_id, e->encoder_id, (long)e->delta,
                (unsigned)e->layer, e->pressed ? 1 : 0);
    if (!sim_link_encoder_event(e)) link_ui_hint_no_computer();
}

int g_answer_count;
void send_question_answer(void *, const deckpult_v0_QuestionAnswer *a) {
    g_answer_count++;
    std::printf("question_answer %s %d\n", a->id, (int)a->action);
    if (!sim_link_question_answer(a)) link_ui_hint_no_computer();
}

bool g_ui_ready;
void changed(void *, deck_change_t what, const char *key_id) {
    if (g_ui_ready) deck_ui_changed(what, key_id);
}

void backlight(uint8_t percent) {
    if (g_backlight != percent) std::printf("backlight %u%%\n", percent);
    g_backlight = percent;
}

// ---- Time and touch ---------------------------------------------------------------------------------------------------
// Headless runs use a virtual clock, so scripted waits are exact and instant.

bool g_virtual_time = true;
uint32_t g_ms;
struct {
    int32_t x, y;
    bool pressed;
} g_touch;

uint32_t tick() {
    if (g_virtual_time) return g_ms;
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// g_touch is a place in the picture; LVGL wants the panel's own coordinates and turns them back, as on the device.
void touch_read(lv_indev_t *indev, lv_indev_data_t *data) {
    lv_display_t *display = lv_indev_get_display(indev);
    int turns = lv_display_get_rotation(display);
    int32_t w = lv_display_get_horizontal_resolution(display), h = lv_display_get_vertical_resolution(display);
    deck_area_t p = deck_turn_area({g_touch.x, g_touch.y, g_touch.x, g_touch.y}, turns % 2 ? h : w, turns % 2 ? w : h, turns);
    data->point.x = p.x1;
    data->point.y = p.y1;
    data->state = g_touch.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void advance(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 5) {
        g_ms += 5;
        hid_engine_poll(&g_engine, g_ms);  // main.cpp loop(): links and HID first, then LVGL
        sim_link_poll(g_ms);
        lv_timer_handler();
    }
}

// ---- Page presenter (--presenter) -------------------------------------------------------------------------------------
// The timing of the ES3C35P's presenter (firmware/src/hw/display_spi.cpp) without its pictures, so that scripts run the
// same swipe code as that board. Frames are not shown: take screenshots only after a swipe has settled.
struct {
    bool active;
    deck_pres_phase_t phase;
    int32_t off;
    deck_settle_t settle;
    uint32_t t0;
} g_pres;

void pres_start_settle(int32_t x0, int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms) {
    deck_settle_init(&g_pres.settle, x0, x1, v0, min_ms, max_ms);
    g_pres.t0 = g_ms;
    g_pres.phase = DECK_PRES_PHASE_SETTLE;
}

deck_pres_phase_t pres_state(int32_t *off, int32_t *vel) {
    if (vel) *vel = 0;
    if (g_pres.phase == DECK_PRES_PHASE_SETTLE) {
        uint32_t t = g_ms - g_pres.t0;
        g_pres.off = deck_settle_pos(&g_pres.settle, t);
        if (vel) *vel = deck_settle_vel(&g_pres.settle, t);
        if (t >= g_pres.settle.dur_ms) g_pres.phase = DECK_PRES_PHASE_HOLD;
    }
    if (off) *off = g_pres.off;
    return g_pres.phase;
}

const deck_presenter_ops_t *sim_presenter(int32_t panel_w, int32_t panel_h) {
    static deck_presenter_ops_t ops;
    ops.pic_slots = 5;
    ops.panel_w = panel_w;
    ops.panel_h = panel_h;
    ops.screen_clean = [] { return true; };
    ops.pic_put = [](int, const lv_area_t *, uint8_t *, int32_t) {};
    ops.pic_from_screen = [](int, int, int) {};
    ops.start = [](int, const deck_pres_view_t *v) { g_pres = {true, DECK_PRES_PHASE_DRAG, v->off, {}, 0}; };
    ops.set_view = [](const deck_pres_view_t *v, int) {
        if (g_pres.phase == DECK_PRES_PHASE_DRAG) g_pres.off = v->off;
    };
    ops.settle = [](int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms) {
        pres_start_settle(g_pres.off, x1, v0, min_ms, max_ms);
    };
    ops.settle_fast = [] {
        int32_t off, vel;
        if (pres_state(&off, &vel) == DECK_PRES_PHASE_SETTLE && g_pres.settle.dur_ms > g_ms - g_pres.t0 + 70)
            pres_start_settle(off, g_pres.settle.x1, vel, 40, 60);
    };
    ops.rebase = [](int, const deck_pres_view_t *v) {
        if (g_pres.active) g_pres.phase = DECK_PRES_PHASE_DRAG, g_pres.off = v->off;
    };
    ops.state = pres_state;
    ops.finish = [] { g_pres = {}; };
    return &ops;
}

// ---- Host messages ----------------------------------------------------------------------------------------------------

deck_t *g_deck;

bool send_host(deckpult_v0_Envelope *msg) {
    deckpult_v0_Error error = deckpult_v0_Error_init_zero;
    bool ok = deck_handle_host_message(g_deck, msg, &error);
    if (!ok) std::printf("error %d: %s\n", (int)error.code, error.message);
    pb_release(deckpult_v0_Envelope_fields, msg);
    return ok;
}

bool send_host_json(const json &j) {
    deckpult_v0_Envelope msg;
    envelope_from_json(j, &msg);
    return send_host(&msg);
}

json read_json(const std::string &path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    return json::parse(in);
}

void send_host_pb(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    deckpult_v0_Envelope msg = deckpult_v0_Envelope_init_zero;
    pb_istream_t is = pb_istream_from_buffer(bytes.data(), bytes.size());
    if (!pb_decode(&is, deckpult_v0_Envelope_fields, &msg))
        throw std::runtime_error(path + ": cannot decode Envelope: " + PB_GET_ERROR(&is));
    send_host(&msg);
}

// {layoutId, revision, startPageId, pages: [Page]} -> LayoutBegin, LayoutPage x n, LayoutCommit
void upload_layout(const json &layout) {
    const json &pages = layout.at("pages");
    uint32_t revision = layout.value("revision", 1u);
    json begin = {{"layoutId", layout.value("layoutId", "sim")},
                  {"revision", revision},
                  {"pageCount", pages.size()},
                  {"startPageId", layout.value("startPageId", "")},
                  {"rotation", layout.value("rotation", 0u)},
                  {"wallpaper", layout.value("wallpaper", "")}};
    if (layout.contains("transition")) begin["transition"] = layout["transition"];
    send_host_json({{"layoutBegin", begin}});
    for (size_t i = 0; i < pages.size(); i++)
        send_host_json({{"layoutPage", {{"revision", revision}, {"index", i}, {"page", pages[i]}}}});
    send_host_json({{"layoutCommit", {{"revision", revision}}}});
}

// ---- Icons ------------------------------------------------------------------------------------------------------------

deck_store_t *g_store;

std::vector<uint8_t> read_bytes(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Relative paths in scripts are relative to the repository (tests/icons/...).
std::string repo_path(const std::string &path) {
    return fs::path(path).is_absolute() ? path : std::string(DECKPULT_REPO_DIR) + "/" + path;
}

// The icon id is the file name up to the first dot (tests/icons: i-<hex>.dpi, i-<hex>.<reason>.dpi).
std::string icon_id_of(const std::string &path) {
    std::string name = fs::path(path).filename().string();
    return name.substr(0, name.find('.'));
}

std::string base64(const uint8_t *data, size_t len) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16 | (i + 1 < len ? (uint32_t)data[i + 1] << 8 : 0) |
                     (i + 2 < len ? data[i + 2] : 0);
        out += k[v >> 18 & 63];
        out += k[v >> 12 & 63];
        out += i + 1 < len ? k[v >> 6 & 63] : '=';
        out += i + 2 < len ? k[v & 63] : '=';
    }
    return out;
}

// IconChunk bodies of `file` (docs/EDITOR.md: at most 4 096 bytes each), chunks [first, last).
std::vector<json> icon_chunks(const std::string &id, const std::vector<uint8_t> &file, size_t chunk) {
    std::vector<json> out;
    for (size_t at = 0; at < file.size() || (at == 0 && file.empty()); at += chunk) {
        size_t n = std::min(chunk, file.size() - at);
        out.push_back({{"iconChunk",
                        {{"iconId", id}, {"offset", at}, {"totalSize", file.size()}, {"data", base64(file.data() + at, n)}}}});
        if (file.empty()) break;
    }
    return out;
}

// --icon: straight into the deck core, as --layout does.
void upload_icon(const std::string &path) {
    for (const json &c : icon_chunks(icon_id_of(path), read_bytes(path), 4096)) send_host_json(c);
}

struct IconNames {
    static void add(void *arg, const char *id) { static_cast<std::vector<std::string> *>(arg)->push_back(id); }
};

std::vector<std::string> stored_icons() {
    std::vector<std::string> ids;
    if (g_store) deck_store_icons(g_store, IconNames::add, &ids);
    std::sort(ids.begin(), ids.end());
    return ids;
}

// ---- Screenshots ------------------------------------------------------------------------------------------------------

uint8_t *g_fb;
uint32_t g_stride;
uint32_t g_fb_size;

int write_screenshot(const std::string &out_path) {
    lv_refr_now(nullptr);
    const int32_t width = lv_display_get_horizontal_resolution(lv_display_get_default());
    const int32_t height = lv_display_get_vertical_resolution(lv_display_get_default());
    std::vector<uint8_t> rgb((size_t)width * height * 3);
    for (int32_t y = 0; y < height; y++) {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(g_fb + (size_t)y * g_stride);
        for (int32_t x = 0; x < width; x++) {
            uint16_t c = src[x];
            uint8_t *d = &rgb[((size_t)y * width + x) * 3];
            d[0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
            d[1] = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
            d[2] = (uint8_t)((c & 0x1F) * 255 / 31);
        }
    }
    if (png_write_rgb(out_path.c_str(), rgb.data(), (uint32_t)width, (uint32_t)height) != 0) {
        std::fprintf(stderr, "deckpult-sim: cannot write %s\n", out_path.c_str());
        return 1;
    }
    std::printf("wrote %s (%dx%d)\n", out_path.c_str(), (int)width, (int)height);
    return 0;
}

// ---- Geometry (tests/ui-geometry/README.md) ------------------------------------------------------------------------

using ojson = nlohmann::ordered_json;

ojson rect_json(const deck_ui_rect_t &r) { return ojson{{"x", r.x}, {"y", r.y}, {"w", r.w}, {"h", r.h}}; }

const char *mode_name(deckpult_v0_PageMode mode) {
    switch (mode) {
        case deckpult_v0_PageMode_PAGE_MODE_GRID: return "PAGE_MODE_GRID";
        case deckpult_v0_PageMode_PAGE_MODE_RING: return "PAGE_MODE_RING";
        case deckpult_v0_PageMode_PAGE_MODE_CAROUSEL: return "PAGE_MODE_CAROUSEL";
        case deckpult_v0_PageMode_PAGE_MODE_SINGLE_WIDGET: return "PAGE_MODE_SINGLE_WIDGET";
        default: return "PAGE_MODE_UNSPECIFIED";
    }
}

// What the UI shows now: one entry of "pages".
ojson geometry_now() {
    const deckpult_v0_Page *page = deck_current_page(g_deck);
    deckpult_v0_PageMode mode = deck_page_mode(g_deck, page);
    ojson out;
    out["pageId"] = page->page_id;
    out["mode"] = mode_name(mode);
    if (mode == deckpult_v0_PageMode_PAGE_MODE_GRID) {
        uint32_t cols, rows;
        deck_page_grid(g_deck, page, &cols, &rows);
        out["cols"] = cols;
        out["rows"] = rows;
    }
    deck_ui_rect_t bar, title, icons, centre;
    if (mode == deckpult_v0_PageMode_PAGE_MODE_RING) {
        out["ringPages"] = deck_ui_ring_pages();
        if (deck_ui_ring_centre(&centre)) out["ringCentre"] = rect_json(centre);
    }
    if (deck_ui_status_bar(&bar, &title, &icons))
        out["statusBar"] = ojson{{"rect", rect_json(bar)}, {"title", rect_json(title)}, {"icons", rect_json(icons)}};
    else
        out["statusBar"] = nullptr;
    ojson tiles = ojson::array(), hidden = ojson::array();
    for (pb_size_t i = 0; i < page->tiles_count; i++) {
        deck_ui_tile_geometry_t g;
        if (!deck_ui_tile_geometry((uint16_t)i, &g)) {
            hidden.push_back(page->tiles[i].key_id);
            continue;
        }
        ojson t;
        t["keyId"] = page->tiles[i].key_id;
        t["rect"] = rect_json(g.rect);
        t["shape"] = g.circle ? "circle" : "rect";
        t["icon"] = g.icon ? rect_json(g.icon_rect) : ojson(nullptr);
        t["label"] = g.label ? ojson{{"rect", rect_json(g.label_rect)}, {"lines", g.label_lines}} : ojson(nullptr);
        tiles.push_back(t);
    }
    out["tiles"] = tiles;
    out["hidden"] = hidden;
    return out;
}

// Every page of the uploaded layout, every ring page of an overfull ring.
int write_geometry(const deck_ui_config_t &cfg, const std::string &board, const std::string &layout_path,
                   const std::string &out_path) {
    if (deck_is_default_layout(g_deck)) {
        std::fprintf(stderr, "deckpult-sim: --geometry needs a --layout that the deck accepted\n");
        return 1;
    }
    std::ifstream in(layout_path);
    ojson doc;
    doc["format"] = 1;
    doc["board"] = ojson{{"id", board},
                         {"width", cfg.width},
                         {"height", cfg.height},
                         {"shape", cfg.round ? "round" : "rect"},
                         {"screenClass", cfg.screen_class == DECK_SCREEN_LARGE    ? "large"
                                         : cfg.screen_class == DECK_SCREEN_MEDIUM ? "medium"
                                                                                  : "small"}};
    doc["layout"] = ojson::parse(in);
    ojson pages = ojson::array();
    const deck_manifest_t *m = deck_manifest(g_deck);
    for (uint16_t i = 0; i < m->page_count; i++) {
        send_host_json({{"activePage", {{"pageId", m->page_ids[i]}}}});
        advance(20);
        uint16_t rings = deck_ui_ring_pages();
        for (uint16_t r = 0; r < rings; r++) {
            deck_ui_show_ring_page(r);
            ojson entry = geometry_now();
            if (rings > 1) entry["ringPage"] = r;
            pages.push_back(entry);
        }
    }
    doc["pages"] = pages;
    // One rectangle per line keeps the files readable and their diffs small.
    static const std::regex rect(R"(\{\s*"x": (-?\d+),\s*"y": (-?\d+),\s*"w": (-?\d+),\s*"h": (-?\d+)\s*\})");
    std::string text = std::regex_replace(doc.dump(1), rect, R"({"x": $1, "y": $2, "w": $3, "h": $4})");
    std::ofstream out(out_path, std::ios::binary);
    out << text << "\n";
    if (!out) {
        std::fprintf(stderr, "deckpult-sim: cannot write %s\n", out_path.c_str());
        return 1;
    }
    std::printf("wrote %s\n", out_path.c_str());
    return 0;
}

// ---- Script -------------------------------------------------------------------------------------------------------

void point_of(const json &target, int32_t *x, int32_t *y) {
    if (target == "testButton") {
        if (!deck_test_screen_button_center(x, y)) throw std::runtime_error("no test screen button");
    } else if (target.is_string()) {
        std::string key = target.get<std::string>();
        if (key.rfind("side:", 0) == 0) {  // "side:volume", "side:mute", ... (deck_ui_side_center)
            if (!deck_ui_side_center(key.c_str() + 5, x, y)) throw std::runtime_error("no side control '" + key + "'");
            return;
        }
        if (key.rfind("question:", 0) == 0) {  // "question:first", "second", "open", "next", "back" (deck_ui_question_center)
            if (!deck_ui_question_center(key.c_str() + 9, x, y)) throw std::runtime_error("no question key '" + key + "'");
            return;
        }
        if (key.rfind("computer:", 0) == 0) {  // "computer:0": a computer's key on the pages panel
            if (!deck_ui_computer_center(std::stoi(key.substr(9)), x, y)) throw std::runtime_error("no key '" + key + "'");
            return;
        }
        if (key.rfind("panel:", 0) == 0) {  // "panel:<page id>": a button of the pages panel
            if (!deck_ui_panel_center(key.c_str() + 6, x, y)) throw std::runtime_error("no page button '" + key + "'");
            return;
        }
        if (!deck_ui_tile_center(key.c_str(), x, y)) throw std::runtime_error("no tile '" + key + "' on screen");
    } else {
        *x = target.at(0).get<int32_t>();
        *y = target.at(1).get<int32_t>();
    }
}

void touch(int32_t x, int32_t y, uint32_t hold_ms) {
    g_touch = {x, y, true};
    advance(hold_ms);
    g_touch.pressed = false;
    advance(100);
}

// Returns the number of failed checks.
int check(const json &want) {
    int failures = 0;
    auto expect = [&](const char *what, const json &got) {
        if (want.contains(what) && want[what] != got) {
            std::printf("FAIL expect %s: wanted %s, got %s\n", what, want[what].dump().c_str(), got.dump().c_str());
            failures++;
        }
    };
    if (g_deck) {
        expect("page", deck_current_page(g_deck)->page_id);
        expect("layout", deck_manifest(g_deck)->layout_id);
        float volume = deck_side(g_deck)->volume;
        expect("volume", volume < 0 ? -1 : (int)std::lround(volume * 100));
        json side = json::array();  // the side controls on screen
        for (const char *name : {"volume", "mute", "top", "middle", "theme", "off"}) {
            int32_t x, y;
            if (deck_ui_side_center(name, &x, &y)) side.push_back(name);
        }
        expect("side", side);
        expect("panel", deck_ui_panel());
        json keys = json::array();  // the keys of the question on screen
        for (const char *name : {"first", "second", "open", "next", "back"}) {
            int32_t x, y;
            if (deck_ui_question_center(name, &x, &y)) keys.push_back(name);
        }
        expect("question", keys);
    }
    expect("hid", g_hid_count);
    expect("keyEvents", g_key_count);
    expect("encoderEvents", g_encoder_count);
    expect("answers", g_answer_count);
    expect("encoderTurn", g_encoder_turn);
    expect("sleeping", deck_ui_sleeping());
    expect("backlight", g_backlight);
    expect("lastHid", g_last_hid);
    expect("reports", g_reports);
    expect("link", hid_link_name(hid_engine_link(&g_engine)));
    expect("idle", hid_engine_idle(&g_engine));
    expect("hint", link_ui_hint_visible());
    expect("pairing", link_ui_pairing_visible());
    expect("update", link_ui_update_visible());
    expect("sent", sim_link_sent());
    expect("ready", sim_link_ready());
    expect("usbClean", sim_link_usb_clean());
    expect("icons", stored_icons());
    if (failures == 0) std::printf("ok   expect %s\n", want.dump().c_str());
    return failures;
}

// {"link": {"usb": true, "ble": false}}: what a computer did to the links, as the USB / BLE tasks would post it.
void set_links(const json &j, const deck_ui_config_t &cfg) {
    if (j.contains("usb")) {
        bool usb = j["usb"].get<bool>();
        if (usb && !cfg.usb_hid) throw std::runtime_error("this board has no USB HID (capabilities.usb_hid)");
        if (usb != g_usb) link_event(usb ? LINK_EVENT_USB_MOUNTED : LINK_EVENT_USB_UNMOUNTED);
        g_usb = usb;
    }
    if (j.contains("usbAsleep")) link_event(j["usbAsleep"].get<bool>() ? LINK_EVENT_USB_SUSPENDED : LINK_EVENT_USB_RESUMED);
    for (int i = 0; i < HID_BLE_LINKS; i++) {
        if (!j.contains(k_ble_names[i])) continue;
        bool ble = j[k_ble_names[i]].get<bool>();
        if (ble != g_ble[i]) link_event(ble ? LINK_EVENT_BLE_CONNECTED : LINK_EVENT_BLE_DISCONNECTED, (uint32_t)i);
        g_ble[i] = ble;
    }
}

int run_script(const json &steps, const deck_ui_config_t &cfg, bool headless, const std::string &out_path) {
    int failures = 0;
    for (const json &step : steps) {
        if (!headless && !step.contains("host")) continue;  // window mode: only host messages; the user does the rest
        int32_t x, y;
        if (step.contains("tap")) {
            point_of(step["tap"], &x, &y);
            touch(x, y, 60);
        } else if (step.contains("long")) {
            point_of(step["long"], &x, &y);
            touch(x, y, 800);
        } else if (step.contains("drag")) {  // {"from": key or [x, y], "by": [dx, dy]} over 300 ms
            // Optional: "ms" (duration), "then": [[dx, dy], ...] (further places, same duration each, finger stays
            // down), "after" (ms to wait once it is lifted).
            const json &d = step["drag"];
            int32_t x1, y1;
            point_of(d.at("from"), &x1, &y1);
            int32_t x2 = x1 + d.at("by").at(0).get<int32_t>(), y2 = y1 + d.at("by").at(1).get<int32_t>();
            int steps = std::max(1, d.value("ms", 300) / 20);
            g_touch = {x1, y1, true};
            advance(20);
            auto move = [&](int32_t xa, int32_t ya, int32_t xb, int32_t yb) {
                for (int i = 1; i <= steps; i++) {
                    g_touch.x = xa + (xb - xa) * i / steps;
                    g_touch.y = ya + (yb - ya) * i / steps;
                    advance(20);
                }
            };
            move(x1, y1, x2, y2);
            for (const json &by : d.value("then", json::array())) {
                int32_t x3 = x1 + by.at(0).get<int32_t>(), y3 = y1 + by.at(1).get<int32_t>();
                move(x2, y2, x3, y3);
                x2 = x3;
                y2 = y3;
            }
            g_touch.pressed = false;
            advance(d.value("after", 600));  // let the scroll settle
        } else if (step.contains("down")) {  // finger stays on the screen until {"up": true}
            point_of(step["down"], &x, &y);
            g_touch = {x, y, true};
            advance(60);
        } else if (step.contains("up")) {
            g_touch.pressed = false;
            advance(100);
        } else if (step.contains("wait")) {
            advance(step["wait"].get<uint32_t>());
        } else if (step.contains("host")) {
            send_host_json(step["host"]);
            advance(20);
        } else if (step.contains("link")) {
            set_links(step["link"], cfg);
            advance(20);
        } else if (step.contains("pairing")) {  // the 6-digit code the BLE stack asks the deck to show
            link_event(LINK_EVENT_PAIRING_CODE, step["pairing"].get<uint32_t>());
            advance(20);
        } else if (step.contains("update")) {  // a firmware update at this percentage; negative = it ended
            int percent = step["update"].get<int>();
            if (percent < 0) link_ui_update_hide();
            else link_ui_update_show(percent);
        } else if (step.contains("pairingEnd")) {  // true = paired, false = failed / timed out / disconnected
            link_event(LINK_EVENT_PAIRING_ENDED, step["pairingEnd"].get<bool>() ? 1 : 0);
            advance(20);
        } else if (step.contains("busy")) {  // {"usb": true}: refuses reports; a number n: takes n more; false: any
            for (auto &[name, busy] : step["busy"].items())
                g_budget[name == "usb" ? HID_LINK_USB : HID_LINK_BLE] =
                    busy.is_boolean() ? (busy.get<bool>() ? 0 : -1) : busy.get<int>();
        } else if (step.contains("clearReports")) {
            g_reports.clear();
        } else if (step.contains("linkUp")) {  // a transport to a host app appears: "usb", "ble", "wifi"
            sim_link_up(sim_link_id(step["linkUp"]), g_ms);
            advance(20);
        } else if (step.contains("linkDown")) {
            sim_link_down(sim_link_id(step["linkDown"]));
            advance(20);
        } else if (step.contains("usb") || step.contains("wifi") || step.contains("ble") || step.contains("ble2") ||
                   step.contains("ble3")) {
            // {"usb": {envelope}}: the host app sends one envelope on that link ("seq" optional)
            const char *name = step.contains("usb") ? "usb" : step.contains("wifi") ? "wifi" : "ble";
            for (const char *ble : k_ble_names)
                if (step.contains(ble)) name = ble;
            sim_link_host(sim_link_id(name), step[name], g_ms);
            advance(20);
        } else if (step.contains("usbText")) {  // bytes that are not frames: text, garbage, half frames
            std::string t = step["usbText"].get<std::string>();
            sim_link_usb_bytes(std::vector<uint8_t>(t.begin(), t.end()), g_ms);
        } else if (step.contains("usbHex")) {
            std::string h = step["usbHex"].get<std::string>();
            std::vector<uint8_t> bytes;
            for (size_t i = 0; i + 1 < h.size(); i += 2) bytes.push_back((uint8_t)std::stoul(h.substr(i, 2), nullptr, 16));
            sim_link_usb_bytes(bytes, g_ms);
        } else if (step.contains("bleMtu")) {  // ATT MTU of the Bluetooth connection (pieces of MTU - 3)
            sim_link_ble_mtu(step["bleMtu"].get<size_t>());
        } else if (step.contains("bleBusy")) {  // true: notifications find no buffer; n: n more pieces; false: any
            const json &b = step["bleBusy"];
            sim_link_ble_busy(b.is_boolean() ? (b.get<bool>() ? 0 : -1) : b.get<int>());
        } else if (step.contains("bleHex")) {  // one raw piece written to RX
            std::string h = step["bleHex"].get<std::string>();
            std::vector<uint8_t> bytes;
            for (size_t i = 0; i + 1 < h.size(); i += 2) bytes.push_back((uint8_t)std::stoul(h.substr(i, 2), nullptr, 16));
            sim_link_ble_piece(bytes, g_ms);
            advance(20);
        } else if (step.contains("bleReconnect")) {  // disconnect + reconnect + subscribe before loop() looks
            sim_link_ble_reconnect(g_ms);
            advance(20);
        } else if (step.contains("iconUpload")) {
            // {"iconUpload": {"file": "tests/icons/good/...", "link": "usb", "chunk": 4096, "first": 0, "count": n,
            //  "id": "..."}}: IconChunks on a link, each followed by a Ping (docs/LINK.md rule 7), as the app sends them.
            const json &u = step["iconUpload"];
            std::string file = repo_path(u.at("file").get<std::string>());
            std::vector<json> chunks = icon_chunks(u.value("id", icon_id_of(file)), read_bytes(file), u.value("chunk", 4096u));
            link_id_t link = sim_link_id(u.value("link", "usb"));
            size_t first = u.value("first", 0u), count = u.value("count", chunks.size());
            for (size_t i = first; i < chunks.size() && i < first + count; i++) {
                sim_link_host(link, chunks[i], g_ms);
                advance(20);
                sim_link_host(link, {{"ping", {{"timestampMs", i}}}}, g_ms);
                advance(20);
            }
        } else if (step.contains("clearSent")) {
            sim_link_clear_sent();
        } else if (step.contains("expect")) {
            failures += check(step["expect"]);
        } else if (step.contains("screenshot")) {  // saved as <main screenshot>-<name>.png
            fs::path main(out_path);
            fs::path path = main.parent_path() / (main.stem().string() + "-" + step["screenshot"].get<std::string>() + ".png");
            if (headless) failures += write_screenshot(path.string());
        } else {
            throw std::runtime_error("unknown script step " + step.dump());
        }
    }
    return failures;
}

// ---- Display ----------------------------------------------------------------------------------------------------

// A round panel only shows the inscribed circle. Cover everything outside it with a thick black ring on the top layer
// (simulator only; the real panel simply has no pixels there).
void add_round_mask(lv_display_t *display, int32_t diameter) {
    int32_t outer = (int32_t)std::ceil(diameter * std::sqrt(2.0)) + 2;
    lv_obj_t *mask = lv_obj_create(lv_display_get_layer_top(display));
    lv_obj_remove_style_all(mask);
    lv_obj_set_clickable(mask, false);
    lv_obj_set_size(mask, outer, outer);
    lv_obj_set_style_radius(mask, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(mask, lv_color_black(), 0);
    lv_obj_set_style_border_opa(mask, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mask, (outer - diameter) / 2, 0);
    lv_obj_center(mask);
}

// Screenshots show the picture as the user sees it, so a turned deck just gets a buffer of the other shape.
void headless_resized(lv_event_t *e) {
    lv_display_t *display = static_cast<lv_display_t *>(lv_event_get_target(e));
    g_stride = lv_draw_buf_width_to_stride(lv_display_get_horizontal_resolution(display), LV_COLOR_FORMAT_RGB565);
    // Automatic stride: LVGL checks a given one against the size before turning.
    lv_display_set_buffers(display, g_fb, nullptr, g_fb_size, LV_DISPLAY_RENDER_MODE_DIRECT);
}

void flush_keep(lv_display_t *display, const lv_area_t *, uint8_t *) { lv_display_flush_ready(display); }

lv_display_t *create_headless(const deck_ui_config_t &cfg, std::vector<uint8_t> &fb) {
    // Direct mode into one full-screen RGB565 buffer, same pixel format as the device.
    g_stride = lv_draw_buf_width_to_stride(cfg.width, LV_COLOR_FORMAT_RGB565);
    uint32_t turned = lv_draw_buf_width_to_stride(cfg.height, LV_COLOR_FORMAT_RGB565) * cfg.width;
    g_fb_size = std::max(g_stride * cfg.height, turned);
    fb.resize(g_fb_size + LV_DRAW_BUF_ALIGN);
    g_fb = reinterpret_cast<uint8_t *>(lv_draw_buf_align(fb.data(), LV_COLOR_FORMAT_RGB565));
    lv_display_t *display = lv_display_create(cfg.width, cfg.height);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(display, g_fb, nullptr, g_stride * cfg.height, g_stride,
                                       LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush_keep);
    lv_display_add_event_cb(display, headless_resized, LV_EVENT_RESOLUTION_CHANGED, nullptr);
    lv_indev_t *pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, touch_read);
    return display;
}

[[noreturn]] void run_window() {
    for (;;) {  // closing the window exits the process (LV_SDL_DIRECT_EXIT); with --pty and no SDL: Ctrl-C
        sim_link_pty_poll(tick());
        sim_link_poll(tick());
        hid_engine_poll(&g_engine, tick());
        uint32_t idle_ms = lv_timer_handler();
        std::this_thread::sleep_for(std::chrono::milliseconds(idle_ms < 5 ? idle_ms : 5));
    }
}

void log_print(lv_log_level_t, const char *message) { std::fputs(message, stderr); }

int usage() {
    std::fprintf(stderr,
                 "usage: deckpult-sim --board <id> [--screenshot out.png] [--flash <dir>] [--layout <file.json>]\n"
                 "                    [--host <file.pb>]... [--script <file.json>] [--test-screen] [--boards-dir <dir>]\n"
                 "                    [--connect usb|ble]... [--pty] [--geometry out.json] [--icon <i-....dpi>]...\n");
    return 2;
}

}  // namespace

int main(int argc, char **argv) {
    std::string board, out, geometry, flash_dir, layout_path, script_path, boards_dir = std::string(DECKPULT_REPO_DIR) + "/boards";
    std::vector<std::string> host_files, connect, icon_files;
    bool test_screen = false, pty = false;
    bool presenter = false;  // swipes as on boards with the page presenter
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--test-screen") {
            test_screen = true;
            continue;
        }
        if (arg == "--presenter") {
            presenter = true;
            continue;
        }
        if (arg == "--pty") {
            pty = true;
            continue;
        }
        if (i + 1 >= argc) return usage();
        if (arg == "--board") board = argv[++i];
        else if (arg == "--screenshot") out = argv[++i];
        else if (arg == "--boards-dir") boards_dir = argv[++i];
        else if (arg == "--flash") flash_dir = argv[++i];
        else if (arg == "--layout") layout_path = argv[++i];
        else if (arg == "--host") host_files.push_back(argv[++i]);
        else if (arg == "--script") script_path = argv[++i];
        else if (arg == "--connect") connect.push_back(argv[++i]);
        else if (arg == "--geometry") geometry = argv[++i];
        else if (arg == "--icon") icon_files.push_back(argv[++i]);
        else return usage();
    }
    if (board.empty()) return usage();
    bool headless = !out.empty() || !geometry.empty();
    if (pty && headless) {
        std::fprintf(stderr, "deckpult-sim: --pty runs in real time; it does not go with --screenshot\n");
        return 2;
    }
#if !LV_USE_SDL
    if (!headless && !pty) {
        std::fprintf(stderr, "deckpult-sim: built without SDL; use --screenshot <file.png> (or --pty)\n");
        return 2;
    }
#endif

    deck_ui_config_t cfg;
    try {
        cfg = load_profile(boards_dir + "/" + board + ".json", board);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "deckpult-sim: %s\n", e.what());
        return 1;
    }

    g_virtual_time = headless;
    [[maybe_unused]] bool window = !headless && LV_USE_SDL;
    lv_init();
    lv_tick_set_cb(tick);
    lv_log_register_print_cb(log_print);
    std::vector<uint8_t> fb;
    lv_display_t *display;
#if LV_USE_SDL
    if (window) {
        display = lv_sdl_window_create(cfg.width, cfg.height);
        lv_sdl_mouse_create();
    } else
#endif
    {
        display = create_headless(cfg, fb);
    }

    const hid_sink_t hid_sink = {nullptr, fake_send};
    hid_engine_init(&g_engine, &hid_sink);
    hid_link_init(&g_engine);

    // A computer on the fake links from the start (--connect usb|ble); scripts change them with {"link": ...}.
    auto connect_links = [&] {
        json links = json::object();
        for (const auto &c : connect) links[c] = true;
        set_links(links, cfg);
    };

    if (test_screen) {
        link_ui_init(&cfg, nullptr);
        deck_test_screen_build(lv_display_get_screen_active(display), &cfg, true, hid_link_send_test_hotkey);
        try {
            connect_links();
        } catch (const std::exception &e) {
            std::fprintf(stderr, "deckpult-sim: %s\n", e.what());
            return 1;
        }
        if (cfg.round) add_round_mask(display, std::min(cfg.width, cfg.height));
        if (!headless) run_window();
        int failures = 0;
        if (!script_path.empty()) {
            try {
                failures += run_script(read_json(script_path), cfg, headless, out);
            } catch (const std::exception &e) {
                std::fprintf(stderr, "deckpult-sim: %s\n", e.what());
                failures++;
            }
        } else {
            // Show the touch marker as if a finger were near the bottom of the screen.
            deck_test_screen_show_touch(cfg.width / 3, cfg.height * 7 / 8, true);
        }
        if (!failures) failures += write_screenshot(out);
        return failures ? 1 : 0;
    }

    // Flash: the given directory (kept), or a temp directory removed at exit.
    bool temp_flash = flash_dir.empty();
    std::error_code ec;
    if (temp_flash) {
        char tmpl[512];
        std::snprintf(tmpl, sizeof(tmpl), "%s/deckpult-sim-XXXXXX", fs::temp_directory_path().string().c_str());
        if (!mkdtemp(tmpl)) {
            std::perror("mkdtemp");
            return 1;
        }
        flash_dir = tmpl;
    }
    fs::create_directories(flash_dir, ec);
    deck_fs_t flash;
    deck_fs_posix_t flash_state;
    if (deck_fs_posix_init(&flash, &flash_state, flash_dir.c_str()) != 0) {
        std::fprintf(stderr, "deckpult-sim: flash path too long: %s\n", flash_dir.c_str());
        return 1;
    }
    deck_store_t store;
    deck_store_open(&store, &flash);
    g_store = &store;
    const deck_screen_t screen = {cfg.width, cfg.height, cfg.round, cfg.screen_class};
    const deck_sinks_t sinks = {nullptr, run_hid, send_key_event, changed, send_encoder_event, send_question_answer};
    g_deck = deck_create(&store, &screen, &sinks);
    int failures = 0;
    if (!g_deck) return 1;

    if (!test_screen) {
        if (presenter) deck_ui_set_presenter(sim_presenter(cfg.width, cfg.height));
        deck_ui_build(lv_display_get_screen_active(display), &cfg, g_deck, backlight);
        g_ui_ready = true;
        // The USB port exists on every board (CDC next to HID on the S3, USB Serial/JTAG on the C3): listening.
        sim_link_init(g_deck, board.c_str(), (uint32_t)cfg.width, (uint32_t)cfg.height, cfg.round, g_caps);
        if (pty && !sim_link_open_pty()) return 1;
        sim_link_up(LINK_USB, tick());
        if (cfg.round) add_round_mask(display, std::min(cfg.width, cfg.height));
        backlight((uint8_t)deck_settings(g_deck)->brightness);  // main.cpp: after the first frame
        try {
            connect_links();
            if (!layout_path.empty()) upload_layout(read_json(layout_path));
            for (const auto &f : icon_files) upload_icon(f);  // after the layout: icons it does not use are not kept
            for (const auto &f : host_files) send_host_pb(f);
            advance(20);
            if (!script_path.empty()) failures += run_script(read_json(script_path), cfg, headless, out);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "deckpult-sim: %s\n", e.what());
            failures++;
        }
        if (!headless) run_window();
        if (!failures && !geometry.empty()) failures += write_geometry(cfg, board, layout_path, geometry);
        if (!failures && !out.empty()) failures += write_screenshot(out);
    }

    sim_link_free();
    deck_destroy(g_deck);
    deck_store_close(&store);
    g_store = nullptr;
    if (temp_flash) fs::remove_all(flash_dir, ec);
    return failures ? 1 : 0;
}
