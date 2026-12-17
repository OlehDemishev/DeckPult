// DeckPult simulator: renders the firmware UI (firmware/src/ui) for a board profile.
//   deckpult-sim --board <id>                      SDL window (if built with DECKPULT_SIM_SDL)
//   deckpult-sim --board <id> --screenshot out.png render headless, write a PNG and exit
//   --test-screen                                  the hardware test screen instead of the deck UI
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "lvgl.h"
#include "png_write.h"
#include "ui/deck_ui.h"
#include "ui/test_screen.h"

namespace {

// Reads the fields the Phase 0 UI needs from boards/<id>.json (same checks as firmware/scripts/board_profile.py).
deck_ui_config_t load_profile(const std::string &path, const std::string &board_id) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("board profile not found: " + path);
    nlohmann::json p = nlohmann::json::parse(in);
    auto need = [&](const nlohmann::json::json_pointer &ptr) -> const nlohmann::json & {
        if (!p.contains(ptr)) throw std::runtime_error(path + ": missing '" + ptr.to_string() + "'");
        return p.at(ptr);
    };
    using ptr = nlohmann::json::json_pointer;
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

    deck_ui_config_t cfg{};
    cfg.width = w.get<int32_t>();
    cfg.height = h.get<int32_t>();
    cfg.round = shape == "round";
    cfg.screen_class = screen_class;
    cfg.usb_hid = usb.get<bool>();
    cfg.app_name = DECKPULT_APP_NAME;
    return cfg;
}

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

bool g_test_screen = false;

void build(lv_display_t *display, const deck_ui_config_t &cfg) {
    if (g_test_screen) {
        deck_test_screen_build(lv_display_get_screen_active(display), &cfg, true);
    } else {
        deck_ui_build(lv_display_get_screen_active(display), &cfg);
    }
    if (cfg.round) add_round_mask(display, std::min(cfg.width, cfg.height));
}

void flush_keep(lv_display_t *display, const lv_area_t *, uint8_t *) { lv_display_flush_ready(display); }

int screenshot(const deck_ui_config_t &cfg, const char *out_path) {
    // Direct mode into one full-screen RGB565 buffer, same pixel format as the device.
    uint32_t stride = lv_draw_buf_width_to_stride(cfg.width, LV_COLOR_FORMAT_RGB565);
    std::vector<uint8_t> fb(stride * cfg.height + LV_DRAW_BUF_ALIGN);
    auto *aligned = reinterpret_cast<uint8_t *>(lv_draw_buf_align(fb.data(), LV_COLOR_FORMAT_RGB565));
    lv_display_t *display = lv_display_create(cfg.width, cfg.height);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(display, aligned, nullptr, stride * cfg.height, stride,
                                       LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush_keep);
    build(display, cfg);
    // Test screen: show the touch marker as if a finger were near the bottom of the screen.
    if (g_test_screen) deck_test_screen_show_touch(cfg.width / 3, cfg.height * 7 / 8, true);
    lv_refr_now(display);

    std::vector<uint8_t> rgb((size_t)cfg.width * cfg.height * 3);
    for (int32_t y = 0; y < cfg.height; y++) {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(aligned + (size_t)y * stride);
        for (int32_t x = 0; x < cfg.width; x++) {
            uint16_t c = src[x];
            uint8_t *d = &rgb[((size_t)y * cfg.width + x) * 3];
            d[0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
            d[1] = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
            d[2] = (uint8_t)((c & 0x1F) * 255 / 31);
        }
    }
    if (png_write_rgb(out_path, rgb.data(), (uint32_t)cfg.width, (uint32_t)cfg.height) != 0) {
        std::fprintf(stderr, "deckpult-sim: cannot write %s\n", out_path);
        return 1;
    }
    std::printf("wrote %s (%dx%d)\n", out_path, (int)cfg.width, (int)cfg.height);
    return 0;
}

int window(const deck_ui_config_t &cfg) {
#if LV_USE_SDL
    lv_display_t *display = lv_sdl_window_create(cfg.width, cfg.height);
    lv_sdl_mouse_create();
    build(display, cfg);
    for (;;) {  // closing the window exits the process (LV_SDL_DIRECT_EXIT)
        uint32_t idle_ms = lv_timer_handler();
        std::this_thread::sleep_for(std::chrono::milliseconds(idle_ms < 5 ? idle_ms : 5));
    }
#else
    (void)cfg;
    std::fprintf(stderr, "deckpult-sim: built without SDL; use --screenshot <file.png>\n");
    return 2;
#endif
}

void log_print(lv_log_level_t, const char *message) { std::fputs(message, stderr); }

int usage() {
    std::fprintf(stderr,
                 "usage: deckpult-sim --board <id> [--screenshot out.png] [--test-screen] [--boards-dir <dir>]\n");
    return 2;
}

}  // namespace

int main(int argc, char **argv) {
    std::string board, out, boards_dir = std::string(DECKPULT_REPO_DIR) + "/boards";
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--test-screen") {
            g_test_screen = true;
            continue;
        }
        if (i + 1 >= argc) return usage();
        if (arg == "--board") board = argv[++i];
        else if (arg == "--screenshot") out = argv[++i];
        else if (arg == "--boards-dir") boards_dir = argv[++i];
        else return usage();
    }
    if (board.empty()) return usage();

    deck_ui_config_t cfg;
    try {
        cfg = load_profile(boards_dir + "/" + board + ".json", board);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "deckpult-sim: %s\n", e.what());
        return 1;
    }

    lv_init();
    lv_log_register_print_cb(log_print);
    return out.empty() ? window(cfg) : screenshot(cfg, out.c_str());
}
