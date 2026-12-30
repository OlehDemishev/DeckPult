// Screenshot smoke check: png_check <file.png> <width> <height> <rect|round> [test-screen]
// Reads a PNG written by deckpult-sim (8-bit RGB, stored deflate blocks), checks its size and that it is not blank.
// For round screens it also checks that the corners are masked black. With test-screen it checks the hardware test
// screen: pure red, green and blue areas, and a white outline on the outermost pixels.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int fail(const char *msg) {
    printf("FAIL %s\n", msg);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 5 && !(argc == 6 && strcmp(argv[5], "test-screen") == 0)) {
        fprintf(stderr, "usage: %s <file.png> <width> <height> <rect|round> [test-screen]\n", argv[0]);
        return 2;
    }
    int test_screen = argc == 6;
    uint32_t want_w = (uint32_t)atoi(argv[2]), want_h = (uint32_t)atoi(argv[3]);
    int round = strcmp(argv[4], "round") == 0;

    FILE *f = fopen(argv[1], "rb");
    if (!f) return fail("cannot open screenshot");
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *png = malloc((size_t)size);
    if (!png || fread(png, 1, (size_t)size, f) != (size_t)size) return fail("cannot read screenshot");
    fclose(f);
    if (size < 8 || memcmp(png, "\x89PNG\r\n\x1a\n", 8) != 0) return fail("not a PNG");

    uint32_t w = 0, h = 0;
    uint8_t *idat = NULL;
    size_t idat_len = 0;
    for (long pos = 8; pos + 12 <= size;) {
        uint32_t len = be32(png + pos);
        const uint8_t *type = png + pos + 4, *data = png + pos + 8;
        if (pos + 12 + (long)len > size) return fail("truncated chunk");
        if (memcmp(type, "IHDR", 4) == 0) {
            w = be32(data);
            h = be32(data + 4);
            if (data[8] != 8 || data[9] != 2) return fail("expected 8-bit RGB");
        } else if (memcmp(type, "IDAT", 4) == 0) {
            idat = realloc(idat, idat_len + len);
            memcpy(idat + idat_len, data, len);
            idat_len += len;
        }
        pos += 12 + len;
    }
    if (w != want_w || h != want_h) {
        printf("FAIL size %ux%u, expected %ux%u\n", w, h, want_w, want_h);
        return 1;
    }

    // Inflate stored blocks only (what png_write.c produces).
    size_t row = 1 + (size_t)w * 3, raw_len = row * h, got = 0;
    uint8_t *raw = malloc(raw_len);
    size_t p = 2;
    for (int final = 0; !final;) {
        if (p + 5 > idat_len) return fail("truncated deflate stream");
        final = idat[p] & 1;
        if ((idat[p] >> 1) & 3) return fail("unsupported deflate block (expected stored)");
        size_t n = idat[p + 1] | (size_t)idat[p + 2] << 8;
        p += 5;
        if (p + n > idat_len || got + n > raw_len) return fail("bad stored block");
        memcpy(raw + got, idat + p, n);
        got += n;
        p += n;
    }
    if (got != raw_len) return fail("pixel data size mismatch");

    // Not blank: several distinct colours, and no single colour covering almost everything.
    enum { MAX_COLOURS = 4096 };
    static uint32_t colours[MAX_COLOURS], counts[MAX_COLOURS];
    size_t n_colours = 0;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *px = raw + y * row + 1 + x * 3;
            uint32_t c = (uint32_t)px[0] << 16 | (uint32_t)px[1] << 8 | px[2];
            size_t i = 0;
            while (i < n_colours && colours[i] != c) i++;
            if (i == n_colours && n_colours < MAX_COLOURS) colours[n_colours++] = c;
            if (i < MAX_COLOURS) counts[i]++;
        }
    }
    uint32_t top = 0;
    for (size_t i = 0; i < n_colours; i++) top = counts[i] > top ? counts[i] : top;
    double top_share = (double)top / ((double)w * h);
    printf("%s: %ux%u, %zu colours, most common %.1f%%\n", argv[1], w, h, n_colours, top_share * 100);
    if (n_colours < 8 || top_share > 0.97) return fail("screenshot looks blank");

    if (round) {
        const uint8_t *corner = raw + 1;  // pixel (0, 0)
        bool drawn = false;  // the background is black too, so look for the page name around the middle
        for (uint32_t y = h / 3; y < h * 2 / 3; y++)
            for (uint32_t i = w / 3 * 3; i < w * 2 / 3 * 3; i++) drawn |= raw[y * row + 1 + i] != 0;
        if (corner[0] | corner[1] | corner[2]) return fail("round screen: corner is not masked");
        if (!test_screen && !drawn) return fail("round screen: nothing drawn in the middle");
    }
    if (test_screen) {
        // Each primary must cover a real area (at least 2 % of the screen), in exactly 255/0/0, 0/255/0, 0/0/255.
        static const uint32_t primaries[3] = {0xFF0000, 0x00FF00, 0x0000FF};
        for (int k = 0; k < 3; k++) {
            uint32_t count = 0;
            for (size_t i = 0; i < n_colours; i++)
                if (colours[i] == primaries[k]) count = counts[i];
            printf("colour %06X: %.1f%%\n", primaries[k], 100.0 * count / ((double)w * h));
            if (count < (double)w * h * 0.02) return fail("test screen: a primary colour area is missing");
        }
        // Outline: the outermost pixels are white (rect), or the circle's outermost pixels are bright (round).
        const uint32_t edge[4][2] = {{w / 2, 0}, {w / 2, h - 1}, {0, h / 2}, {w - 1, h / 2}};
        for (int k = 0; k < 4; k++) {
            const uint8_t *px = raw + edge[k][1] * row + 1 + edge[k][0] * 3;
            int min = round ? 160 : 255;
            if (px[0] < min || px[1] < min || px[2] < min) {
                printf("pixel (%u, %u) = %u/%u/%u\n", edge[k][0], edge[k][1], px[0], px[1], px[2]);
                return fail("test screen: no outline on the outermost pixels");
            }
        }
        if (!round) {
            const uint8_t *first = raw + 1, *last = raw + (h - 1) * row + 1 + (w - 1) * 3;
            if ((first[0] & first[1] & first[2] & last[0] & last[1] & last[2]) != 255)
                return fail("test screen: corners are not white");
        }
    }
    printf("ok\n");
    return 0;
}
