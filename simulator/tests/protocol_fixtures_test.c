// Protocol fixtures: every tests/protocol-fixtures/pb/*.pb must decode with nanopb (PB_ENABLE_MALLOC, as on the device)
// and re-encode to identical bytes. Usage: protocol_fixtures_test <fixtures-pb-dir>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deckpult.pb.h"
#include "pb_decode.h"
#include "pb_encode.h"

#ifndef PB_ENABLE_MALLOC
#error "nanopb must be built with PB_ENABLE_MALLOC (pages, tiles and icon data are FT_POINTER)"
#endif

static unsigned char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *data = malloc(size > 0 ? (size_t)size : 1);
    *len = data ? fread(data, 1, (size_t)size, f) : 0;
    fclose(f);
    if (data && *len != (size_t)size) {
        free(data);
        return NULL;
    }
    return data;
}

static int check_fixture(const char *path) {
    size_t len = 0;
    unsigned char *in = read_file(path, &len);
    if (!in) {
        printf("FAIL %s: cannot read\n", path);
        return 0;
    }
    int ok = 0;
    deckpult_v0_Envelope msg = deckpult_v0_Envelope_init_zero;
    pb_istream_t is = pb_istream_from_buffer(in, len);
    size_t out_len = 0;
    unsigned char *out = NULL;
    if (!pb_decode(&is, deckpult_v0_Envelope_fields, &msg)) {
        printf("FAIL %s: decode: %s\n", path, PB_GET_ERROR(&is));
    } else if (!pb_get_encoded_size(&out_len, deckpult_v0_Envelope_fields, &msg)) {
        printf("FAIL %s: encoded size\n", path);
    } else if (!(out = malloc(out_len ? out_len : 1))) {
        printf("FAIL %s: out of memory\n", path);
    } else {
        pb_ostream_t os = pb_ostream_from_buffer(out, out_len);
        if (!pb_encode(&os, deckpult_v0_Envelope_fields, &msg)) {
            printf("FAIL %s: encode: %s\n", path, PB_GET_ERROR(&os));
        } else if (os.bytes_written != len || memcmp(in, out, len) != 0) {
            printf("FAIL %s: re-encoded bytes differ (%zu vs %zu bytes)\n", path, (size_t)os.bytes_written, len);
        } else {
            printf("ok   %s (%zu bytes)\n", path, len);
            ok = 1;
        }
    }
    pb_release(deckpult_v0_Envelope_fields, &msg);
    free(out);
    free(in);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixtures-pb-dir>\n", argv[0]);
        return 2;
    }
    DIR *dir = opendir(argv[1]);
    if (!dir) {
        printf("FAIL cannot open %s\n", argv[1]);
        return 1;
    }
    int total = 0, passed = 0;
    struct dirent *e;
    while ((e = readdir(dir)) != NULL) {
        size_t n = strlen(e->d_name);
        if (n < 4 || strcmp(e->d_name + n - 3, ".pb") != 0) continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", argv[1], e->d_name);
        total++;
        passed += check_fixture(path);
    }
    closedir(dir);
    printf("%d/%d fixtures round-trip\n", passed, total);
    if (total == 0) {
        printf("FAIL no fixtures found in %s\n", argv[1]);
        return 1;
    }
    return passed == total ? 0 : 1;
}
