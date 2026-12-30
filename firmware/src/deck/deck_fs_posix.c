// deck_fs over stdio/POSIX: a temp directory on the host, the LittleFS VFS mount on the device.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "deck_alloc.h"
#include "deck_fs.h"

static int full_path(const deck_fs_posix_t *p, const char *path, char *out, size_t size) {
    int n = path[0] ? snprintf(out, size, "%s/%s", p->root, path) : snprintf(out, size, "%s", p->root);
    return n > 0 && (size_t)n < size ? 0 : -1;
}

static int posix_read(void *ctx, const char *path, size_t max_len, uint8_t **data, size_t *len) {
    char full[224];
    *data = NULL;
    *len = 0;
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    FILE *f = fopen(full, "rb");
    if (!f) return errno == ENOENT ? DECK_FS_NOT_FOUND : -1;
    setvbuf(f, NULL, _IONBF, 0);  // has to come before the first access
    int rc = -1;
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size >= 0 && (size_t)size <= max_len && fseek(f, 0, SEEK_SET) == 0) {
        uint8_t *buf = deck_big_alloc(size > 0 ? (size_t)size : 1);
        // In small pieces: a read from flash holds back most interrupts of both cores, and an RGB panel cannot wait.
        size_t got = 0, n = 1;
        while (buf && got < (size_t)size && n) {
            size_t want = (size_t)size - got;
            n = fread(buf + got, 1, want < 512 ? want : 512, f);
            got += n;
        }
        if (buf && got == (size_t)size) {
            *data = buf;
            *len = (size_t)size;
            rc = 0;
        } else {
            free(buf);
        }
    }
    fclose(f);
    return rc;
}

static int posix_write(void *ctx, const char *path, const void *data, size_t len) {
    char full[224];
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    FILE *f = fopen(full, "wb");
    if (!f) return -1;
    bool ok = fwrite(data, 1, len, f) == len;
    ok = fflush(f) == 0 && ok;
#ifndef ESP_PLATFORM
    ok = fsync(fileno(f)) == 0 && ok;  // LittleFS commits the file on close
#endif
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}

static int posix_append(void *ctx, const char *path, const void *data, size_t len) {
    char full[224];
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    FILE *f = fopen(full, "ab");
    if (!f) return -1;
    bool ok = fwrite(data, 1, len, f) == len;
    ok = fflush(f) == 0 && ok;
#ifndef ESP_PLATFORM
    ok = fsync(fileno(f)) == 0 && ok;
#endif
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}

static int posix_read_at(void *ctx, const char *path, size_t offset, void *out, size_t len, size_t *got) {
    char full[224];
    *got = 0;
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    FILE *f = fopen(full, "rb");
    if (!f) return errno == ENOENT ? DECK_FS_NOT_FOUND : -1;
    int rc = -1;
    if (fseek(f, (long)offset, SEEK_SET) == 0) {
        *got = fread(out, 1, len, f);
        rc = ferror(f) ? -1 : 0;
    }
    fclose(f);
    return rc;
}

static int posix_size(void *ctx, const char *path, size_t *size) {
    char full[224];
    struct stat st;
    *size = 0;
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    if (stat(full, &st) != 0) return errno == ENOENT ? DECK_FS_NOT_FOUND : -1;
    *size = (size_t)st.st_size;
    return 0;
}

static int posix_rename(void *ctx, const char *from, const char *to) {
    char a[224], b[224];
    if (full_path(ctx, from, a, sizeof(a)) || full_path(ctx, to, b, sizeof(b))) return -1;
    return rename(a, b) == 0 ? 0 : -1;
}

static int posix_remove(void *ctx, const char *path) {
    char full[224];
    struct stat st;
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    if (stat(full, &st) != 0) return errno == ENOENT ? 0 : -1;
    return (S_ISDIR(st.st_mode) ? rmdir(full) : unlink(full)) == 0 ? 0 : -1;
}

static int posix_mkdir(void *ctx, const char *path) {
    char full[224];
    if (full_path(ctx, path, full, sizeof(full))) return -1;
    return mkdir(full, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

static int posix_list(void *ctx, const char *dir, deck_fs_entry_cb cb, void *arg) {
    char full[224], entry[288];
    if (full_path(ctx, dir, full, sizeof(full))) return -1;
    DIR *d = opendir(full);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        snprintf(entry, sizeof(entry), "%s/%s", full, e->d_name);
        bool is_dir = stat(entry, &st) == 0 && S_ISDIR(st.st_mode);
        cb(arg, e->d_name, is_dir);
    }
    closedir(d);
    return 0;
}

int deck_fs_posix_init(deck_fs_t *fs, deck_fs_posix_t *state, const char *root) {
    int n = snprintf(state->root, sizeof(state->root), "%s", root);
    *fs = (deck_fs_t){
        .ctx = state,
        .read = posix_read,
        .write = posix_write,
        .rename = posix_rename,
        .remove = posix_remove,
        .mkdir = posix_mkdir,
        .list = posix_list,
        .append = posix_append,
        .read_at = posix_read_at,
        .size = posix_size,
    };
    return n > 0 && (size_t)n < sizeof(state->root) ? 0 : -1;
}

static int no_write(void *ctx, const char *path, const void *data, size_t len) {
    (void)ctx, (void)path, (void)data, (void)len;
    return -1;
}

static int no_rename(void *ctx, const char *from, const char *to) {
    (void)ctx, (void)from, (void)to;
    return -1;
}

static int no_change(void *ctx, const char *path) {
    (void)ctx, (void)path;
    return -1;
}

void deck_fs_read_only(deck_fs_t *fs) {
    fs->write = fs->append = no_write;
    fs->rename = no_rename;
    fs->remove = fs->mkdir = no_change;
}
