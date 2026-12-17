// Screenshot smoke check: png_check <file.png> <width> <height> <rect|round>
// Reads a PNG written by deckpult-sim (8-bit RGB, stored deflate blocks), checks its size and that it is not blank.
// For round screens it also checks that the corners are masked black.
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
    if (argc != 5) {
        fprintf(stderr, "usage: %s <file.png> <width> <height> <rect|round>\n", argv[0]);
        return 2;
    }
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
        const uint8_t *centre = raw + (h / 2) * row + 1 + (w / 2) * 3;
        if (corner[0] | corner[1] | corner[2]) return fail("round screen: corner is not masked");
        if (!(centre[0] | centre[1] | centre[2])) return fail("round screen: centre is black");
    }
    printf("ok\n");
    return 0;
}
