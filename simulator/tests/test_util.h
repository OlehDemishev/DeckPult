// Small helpers for the C unit tests: checks, temp directories, protocol fixtures and a file system that loses power.
#pragma once

#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "deck/deck_fs.h"
#include "pb_decode.h"
#include "proto/deckpult.pb.h"

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"  // each test uses a different subset
#endif

static int g_failures;
static int g_checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failures++;                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)
#define CHECK_STR(a, b)                                                                            \
    do {                                                                                           \
        g_checks++;                                                                                \
        const char *a_ = (a), *b_ = (b);                                                           \
        if (strcmp(a_, b_) != 0) {                                                                 \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, a_, b_); \
        }                                                                                          \
    } while (0)

static bool g_quiet_log;  // tests that expect log lines can silence them

// The deck code logs through deck_log() (firmware: serial log).
void deck_log(const char *fmt, ...) {
    if (g_quiet_log) return;
    va_list args;
    va_start(args, fmt);
    fputs("  log: ", stdout);
    vprintf(fmt, args);
    fputc('\n', stdout);
    va_end(args);
}

static int test_summary(const char *name) {
    printf("%s: %d checks, %d failed\n", name, g_checks, g_failures);
    return g_failures ? 1 : 0;
}

// ---- Temp directories -----------------------------------------------------------------------------------------------

static void rm_tree(const char *path) {
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        char child[512];
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            rm_tree(child);
        }
        closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void make_temp_dir(char *out, size_t size) {
    const char *base = getenv("TMPDIR");
    snprintf(out, size, "%s/deckpult-test-XXXXXX", base && base[0] ? base : "/tmp");
    if (!mkdtemp(out)) {
        perror("mkdtemp");
        exit(2);
    }
}

// Lists a directory as "name,name,..." (sorted, directories marked with '/'); for checks on what is left on flash.
static void list_dir(const char *path, char *out, size_t size) {
    char names[64][64];
    int n = 0;
    DIR *d = opendir(path);
    out[0] = 0;
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < 64) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[512];
        struct stat st;
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        snprintf(names[n++], sizeof(names[0]), "%s%s", e->d_name,
                 stat(child, &st) == 0 && S_ISDIR(st.st_mode) ? "/" : "");
    }
    closedir(d);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(names[j], names[i]) < 0) {
                char t[64];
                strcpy(t, names[i]);
                strcpy(names[i], names[j]);
                strcpy(names[j], t);
            }
    for (int i = 0; i < n; i++) {
        size_t len = strlen(out);
        snprintf(out + len, size - len, "%s%s", i ? "," : "", names[i]);
    }
}

static void write_bytes(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, len, f) != len) {
        perror(path);
        exit(2);
    }
    fclose(f);
}

static uint8_t *read_bytes(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc(size > 0 ? (size_t)size : 1);
    *len = fread(buf, 1, (size_t)size, f);
    fclose(f);
    return buf;
}

// ---- Protocol fixtures (tests/protocol-fixtures/pb) -----------------------------------------------------------------

static const char *g_fixtures_dir;

// Decodes one fixture Envelope; release with pb_release(deckpult_v0_Envelope_fields, out).
static void load_fixture(const char *name, deckpult_v0_Envelope *out) {
    char path[512];
    size_t len = 0;
    snprintf(path, sizeof(path), "%s/%s.pb", g_fixtures_dir, name);
    uint8_t *buf = read_bytes(path, &len);
    memset(out, 0, sizeof(*out));
    pb_istream_t is = pb_istream_from_buffer(buf, len);
    if (!buf || !pb_decode(&is, deckpult_v0_Envelope_fields, out)) {
        printf("cannot load fixture %s\n", path);
        exit(2);
    }
    free(buf);
}

// ---- A file system that loses power -------------------------------------------------------------------------------
// Counts every step that changes the flash (write, append, rename, remove, mkdir). Step `fail_at` (1-based) fails: a
// write or append there stores only the first half of its data, any other step does nothing. Then either power is
// lost (every later call fails too) or, with `once`, the device keeps running and later steps work (a flash worn out).
// With `capacity` > 0 (and `root`, the inner file system's directory) it is a small flash: a write or append that would
// make the files under `root` larger than `capacity` bytes fails and writes nothing.

typedef struct {
    deck_fs_t inner;
    int steps;
    int fail_at;  // 0 = never
    bool once;
    bool failed;  // step fail_at was reached
    bool dead;
    const char *root;
    size_t capacity;
    uint32_t full;  // writes refused for lack of room
} fault_fs_t;

static size_t du(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (size_t)st.st_size;
    size_t total = 0;
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[512];
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        total += du(child);
    }
    if (d) closedir(d);
    return total;
}

// Would writing `len` bytes to `path` (replacing it unless `append`) overflow the small flash?
static bool fault_no_room(fault_fs_t *f, const char *path, size_t len, bool append) {
    if (!f->capacity) return false;
    char full[512];
    snprintf(full, sizeof(full), "%s/%s", f->root, path);
    size_t used = du(f->root), old = append ? 0 : du(full);
    if (used - old + len <= f->capacity) return false;
    f->full++;
    return true;
}

static bool fault_step(fault_fs_t *f) {
    if (f->dead) return false;
    if (++f->steps != f->fail_at) return true;
    f->failed = true;
    f->dead = !f->once;
    return false;
}

static int fault_read(void *ctx, const char *path, size_t max, uint8_t **data, size_t *len) {
    fault_fs_t *f = ctx;
    *data = NULL;
    if (f->dead) return -1;
    return f->inner.read(f->inner.ctx, path, max, data, len);
}

static int fault_write(void *ctx, const char *path, const void *data, size_t len) {
    fault_fs_t *f = ctx;
    bool was_alive = !f->dead;
    if (fault_step(f)) return fault_no_room(f, path, len, false) ? -1 : f->inner.write(f->inner.ctx, path, data, len);
    if (was_alive) f->inner.write(f->inner.ctx, path, data, len / 2);  // torn write at the failing step
    return -1;
}

static int fault_append(void *ctx, const char *path, const void *data, size_t len) {
    fault_fs_t *f = ctx;
    bool was_alive = !f->dead;
    if (fault_step(f)) return fault_no_room(f, path, len, true) ? -1 : f->inner.append(f->inner.ctx, path, data, len);
    if (was_alive) f->inner.append(f->inner.ctx, path, data, len / 2);  // torn append at the failing step
    return -1;
}

static int fault_read_at(void *ctx, const char *path, size_t offset, void *out, size_t len, size_t *got) {
    fault_fs_t *f = ctx;
    *got = 0;
    return f->dead ? -1 : f->inner.read_at(f->inner.ctx, path, offset, out, len, got);
}

static int fault_size(void *ctx, const char *path, size_t *size) {
    fault_fs_t *f = ctx;
    *size = 0;
    return f->dead ? -1 : f->inner.size(f->inner.ctx, path, size);
}

static int fault_rename(void *ctx, const char *from, const char *to) {
    fault_fs_t *f = ctx;
    return fault_step(f) ? f->inner.rename(f->inner.ctx, from, to) : -1;
}

static int fault_remove(void *ctx, const char *path) {
    fault_fs_t *f = ctx;
    return fault_step(f) ? f->inner.remove(f->inner.ctx, path) : -1;
}

static int fault_mkdir(void *ctx, const char *path) {
    fault_fs_t *f = ctx;
    return fault_step(f) ? f->inner.mkdir(f->inner.ctx, path) : -1;
}

static int fault_list(void *ctx, const char *dir, deck_fs_entry_cb cb, void *arg) {
    fault_fs_t *f = ctx;
    return f->dead ? -1 : f->inner.list(f->inner.ctx, dir, cb, arg);
}

static void fault_fs_init(deck_fs_t *fs, fault_fs_t *f, const deck_fs_t *inner, int fail_at) {
    memset(f, 0, sizeof(*f));
    f->inner = *inner;
    f->fail_at = fail_at;
    *fs = (deck_fs_t){f, fault_read, fault_write, fault_rename, fault_remove, fault_mkdir, fault_list,
                      fault_append, fault_read_at, fault_size};
}

// A flash of `capacity` bytes over the directory `root` (the inner file system's root).
static void small_fs_init(deck_fs_t *fs, fault_fs_t *f, const deck_fs_t *inner, const char *root, size_t capacity) {
    fault_fs_init(fs, f, inner, 0);
    f->root = root;
    f->capacity = capacity;
}
