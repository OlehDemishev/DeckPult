// Unit tests for firmware/src/hw/hw_logic.c: touch record parsing, coordinate mapping, panel alignment, backlight
// mapping and the IO expander guard. Plain C, no framework: each CHECK prints the failing line.
#include <stdio.h>

#include "hw_logic.h"

static int failures;

#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                            \
        }                                                          \
    } while (0)

static void test_st77922(void) {
    deck_point_t p = {-1, -1};
    // Record layout (xiaozhi-esp32 ES3C35P board): byte0 bit7 valid, X = byte0[5:0]:byte1, Y = byte2[5:0]:byte3.
    uint8_t records[3 * 7] = {
        0x00, 0x10, 0x00, 0x20, 0, 0, 0,  // slot 0 not valid
        0x81, 0x3F, 0xC1, 0xDF, 0, 0, 0,  // slot 1: X = 0x13F = 319, Y = 0x1DF = 479 (bits 6-7 of byte 2 ignored)
        0x80, 0x05, 0x00, 0x06, 0, 0, 0,  // slot 2: X = 5, Y = 6
    };
    CHECK(deck_st77922_parse(0x08, records, 3, &p) == 2);
    CHECK(p.x == 319 && p.y == 479);  // first valid record wins
    CHECK(deck_st77922_parse(0x00, records, 3, &p) == 0);  // info bit 3 clear: no touch, records ignored
    uint8_t none[7] = {0x7F, 0xFF, 0x3F, 0xFF, 0, 0, 0};    // valid bit clear
    CHECK(deck_st77922_parse(0x08, none, 1, &p) == 0);
    uint8_t edge[7] = {0xBF, 0xFF, 0x3F, 0xFF, 0, 0, 0};    // 14-bit maximum
    CHECK(deck_st77922_parse(0x08, edge, 1, &p) == 1 && p.x == 0x3FFF && p.y == 0x3FFF);
}

static void test_gt911(void) {
    CHECK(deck_gt911_point_count(0x00, 5) == -1);  // not ready
    CHECK(deck_gt911_point_count(0x80, 5) == 0);   // ready, finger lifted
    CHECK(deck_gt911_point_count(0x83, 5) == 3);
    CHECK(deck_gt911_point_count(0x83, 1) == 1);   // capped to what we read
    CHECK(deck_gt911_point_count(0x86, 5) == -1);  // more than 5: bad read
    CHECK(deck_gt911_point_count(0x92, 5) == 2);   // bit 4 (key) does not change the count
    uint8_t rec[8] = {0, 0xFF, 0x03, 0x57, 0x02, 0, 0, 0};
    deck_point_t p;
    deck_gt911_point(rec, &p);
    CHECK(p.x == 1023 && p.y == 599);
}

static void test_cst816(void) {
    deck_point_t p = {0, 0};
    uint8_t lifted[5] = {0x00, 0x00, 0x10, 0x00, 0x20};
    CHECK(deck_cst816_parse(lifted, &p) == 0);
    uint8_t touch[5] = {0x01, 0x80, 0xEF, 0x40, 0x78};  // event flags in bits 6-7 of the high bytes
    CHECK(deck_cst816_parse(touch, &p) == 1 && p.x == 239 && p.y == 120);
}

static void test_map(void) {
    deck_point_t r = {10, 20}, p;
    p = deck_touch_map(r, 320, 480, false, false, false);
    CHECK(p.x == 10 && p.y == 20);
    p = deck_touch_map(r, 320, 480, false, true, false);
    CHECK(p.x == 309 && p.y == 20);
    p = deck_touch_map(r, 320, 480, false, false, true);
    CHECK(p.x == 10 && p.y == 459);
    // Swap: the controller's X runs along the screen height; mirroring applies before the swap (esp_lcd_touch order).
    p = deck_touch_map(r, 320, 480, true, false, false);
    CHECK(p.x == 20 && p.y == 10);
    p = deck_touch_map(r, 320, 480, true, true, false);
    CHECK(p.x == 20 && p.y == 469);
    p = deck_touch_map(r, 320, 480, true, false, true);
    CHECK(p.x == 299 && p.y == 10);
    // Out of range values are clamped to the screen.
    deck_point_t big = {5000, -3};
    p = deck_touch_map(big, 240, 240, false, false, false);
    CHECK(p.x == 239 && p.y == 0);
    p = deck_touch_map(big, 240, 240, false, true, true);
    CHECK(p.x == 0 && p.y == 239);
}

static void test_align(void) {
    int32_t x1 = 5, x2 = 9;
    deck_align_x(&x1, &x2, 4);
    CHECK(x1 == 4 && x2 == 11);
    x1 = 0, x2 = 319;
    deck_align_x(&x1, &x2, 4);
    CHECK(x1 == 0 && x2 == 319);
    x1 = 8, x2 = 8;
    deck_align_x(&x1, &x2, 4);
    CHECK(x1 == 8 && x2 == 11 && (x2 - x1 + 1) % 4 == 0);
    x1 = 7, x2 = 13;
    deck_align_x(&x1, &x2, 1);
    CHECK(x1 == 7 && x2 == 13);
}

static void test_backlight(void) {
    CHECK(deck_backlight_ledc_duty(0, 1023, true) == 0);
    CHECK(deck_backlight_ledc_duty(100, 1023, true) == 1023);
    CHECK(deck_backlight_ledc_duty(50, 1023, true) == 511);
    CHECK(deck_backlight_ledc_duty(200, 1023, true) == 1023);  // above 100 % counts as 100 %
    CHECK(deck_backlight_ledc_duty(0, 1023, false) == 1023);   // active low: off = full duty
    CHECK(deck_backlight_ledc_duty(100, 1023, false) == 0);

    // Inverted expander PWM (7B): 100 % -> value 0; 0 % -> value 100 clamped to 97, and the enable output drops.
    deck_expander_backlight_t b = deck_backlight_expander(100, true);
    CHECK(b.enable && b.pwm == 0);
    b = deck_backlight_expander(0, true);
    CHECK(!b.enable && b.pwm == 97 * 255 / 100);
    b = deck_backlight_expander(1, true);
    CHECK(b.enable && b.pwm == 97 * 255 / 100);  // 99 -> clamped
    b = deck_backlight_expander(50, true);
    CHECK(b.enable && b.pwm == 50 * 255 / 100);
    b = deck_backlight_expander(150, true);
    CHECK(b.enable && b.pwm == 0);
    // Not inverted: the vendor clamp still caps the register value.
    b = deck_backlight_expander(100, false);
    CHECK(b.enable && b.pwm == 97 * 255 / 100);
    b = deck_backlight_expander(20, false);
    CHECK(b.enable && b.pwm == 20 * 255 / 100);
}

// Feeds readings every 8 ms ('#' = touching at x, '.' = nothing) and counts the presses that come out.
static int presses(const char *readings, int32_t x_step, int *down_reads) {
    deck_touch_filter_t f = {0};
    bool was = false;
    int count = 0;
    uint32_t now = 0xFFFFFFF0u;  // the clock wraps during the test
    *down_reads = 0;
    for (int i = 0; readings[i]; i++, now += 8) {
        deck_point_t p = {100 + i * x_step, 50};
        bool down = deck_touch_filter(&f, readings[i] == '#', &p, now);
        if (down && !was) count++;
        if (down) (*down_reads)++;
        was = down;
    }
    return count;
}

static void test_touch_filter(void) {
    int down;
    CHECK(presses("..........", 0, &down) == 0 && down == 0);
    CHECK(presses("#####..........", 0, &down) == 1 && down == 5 + 8);  // held for 60 ms, then lifted
    CHECK(presses("#####.####..........", 0, &down) == 1);              // one lost reading
    CHECK(presses("###.#.#..#.......#..........", 0, &down) == 1);      // a finger that is lifted slowly
    CHECK(presses("#####.........#####..........", 0, &down) == 2);     // a real double tap (72 ms apart)
    CHECK(presses("##########..........", 5, &down) == 1 && down == 10);  // a swipe ends at once
    // Another finger, far away, within the hold: two contacts, and the first ends where it was.
    deck_touch_filter_t f = {0};
    deck_point_t p = {10, 10};
    CHECK(deck_touch_filter(&f, true, &p, 0));
    CHECK(deck_touch_filter(&f, false, &p, 8));
    p = (deck_point_t){200, 10};
    CHECK(!deck_touch_filter(&f, true, &p, 16) && p.x == 10);
    p = (deck_point_t){200, 10};
    CHECK(deck_touch_filter(&f, true, &p, 24) && p.x == 200);
}

static void test_turned(void) {
    enum { W = 48, H = 40 };  // native panel; pixel value = its own place in the turned picture
    static uint16_t picture[W * H], panel[W * H];
    for (int turns = 0; turns < 4; turns++) {
        int pw = turns % 2 ? H : W, ph = turns % 2 ? W : H;
        for (int i = 0; i < W * H; i++) picture[i] = (uint16_t)(i + 1), panel[i] = 0;
        // Two areas, one of them odd-sized and larger than a copy block.
        deck_area_t areas[2] = {{0, 0, pw - 1, 18}, {0, 19, pw - 1, ph - 1}};
        for (int i = 0; i < 2; i++) {
            deck_area_t a = areas[i], to = deck_turn_area(a, W, H, turns);
            CHECK(to.x1 >= 0 && to.y1 >= 0 && to.x2 < W && to.y2 < H && to.x1 <= to.x2 && to.y1 <= to.y2);
            deck_turn_pixels(picture + a.y1 * pw + a.x1, pw, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1, panel + to.y1 * W + to.x1, W,
                             turns);
        }
        // Where LVGL's lv_display_rotate_point() puts a touch at panel pixel x, y.
        int wrong = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int px = turns == 0 ? x : turns == 1 ? H - 1 - y : turns == 2 ? W - 1 - x : y;
                int py = turns == 0 ? y : turns == 1 ? x : turns == 2 ? H - 1 - y : W - 1 - x;
                wrong += panel[y * W + x] != picture[py * pw + px];
            }
        CHECK(wrong == 0);
    }
}

static void test_expander_guard(void) {
    CHECK(deck_expander_guard(0x58, 0x20) == 0x58);  // 7B initial_output passes unchanged
    CHECK(deck_expander_guard(0xFF, 0x20) == 0xDF);  // the vendor's start value would select CAN: bit 5 cleared
    CHECK(deck_expander_guard(0x20, 0x20) == 0x00);
    for (int v = 0; v < 256; v++) CHECK((deck_expander_guard((uint8_t)v, 0x20) & 0x20) == 0);
    CHECK(deck_expander_guard(0xFF, 0x00) == 0xFF);  // boards without a forbidden bit
}

int main(void) {
    test_st77922();
    test_gt911();
    test_cst816();
    test_map();
    test_touch_filter();
    test_align();
    test_backlight();
    test_expander_guard();
    test_turned();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
