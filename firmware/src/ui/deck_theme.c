#include "deck_theme.h"

static const deck_theme_t k_dark = {
    .bg = 0x000000, .tile = 0x1F1F22, .tint_base = 0x0B0B0D, .text = 0xFFFFFF, .muted = 0x8E8E93, .caption = 0xFF9F0A,
    .dot = 0x5A5A5F, .fill = 0xFFFFFF, .box = 0x2C2C2E, .accent = 0x0A84FF, .warn = 0xFF9F0A, .red = 0xFF453A,
    .question = 0x2A1D0C, .question_edge = 0xD97706, .question_text = 0xFBBF24,
    .cloud = 0xAEBBCB, .moon = 0xD8DEE9, .flake = 0xE8EDF2,
};

// The background has the same red and green in RGB565 as well: others look pink or green on the screen.
static const deck_theme_t k_light = {
    .light = true,
    .bg = 0xEFEFF4, .tile = 0xFFFFFF, .tint_base = 0xFFFFFF, .text = 0x000000, .muted = 0x6C6C70, .caption = 0xC93400,
    .dot = 0xB4B4BA, .fill = 0x3C3C43, .box = 0xD1D1D6, .accent = 0x007AFF, .warn = 0xC93400, .red = 0xE0281E,
    .question = 0xFFF1D6, .question_edge = 0xD97706, .question_text = 0x8A4B00,
    .cloud = 0x9FB0C4, .moon = 0x8FA0B8, .flake = 0x8FA8C4,
};

const deck_theme_t *deck_theme = &k_dark;

void deck_theme_set(bool light) { deck_theme = light ? &k_light : &k_dark; }

uint16_t deck_theme_bg565(void) {
    uint32_t c = deck_theme->bg;
    return (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F));
}
