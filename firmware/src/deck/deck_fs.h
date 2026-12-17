// The few file operations the layout store needs. Plain C, no Arduino: the firmware and the host tests both use
// deck_fs_posix (LittleFS is mounted into the ESP-IDF VFS, so stdio and rename work there too); tests wrap it to
// inject failures. Paths are relative to the root given to deck_fs_posix_init. Every function returns 0 on success.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DECK_FS_NOT_FOUND 1  // read(): the file does not exist (any other non-zero value is an error)

typedef void (*deck_fs_entry_cb)(void *arg, const char *name, bool is_dir);

typedef struct deck_fs {
    void *ctx;
    // Reads the whole file into a malloc'd buffer (caller frees). Files larger than `max_len` are an error.
    int (*read)(void *ctx, const char *path, size_t max_len, uint8_t **data, size_t *len);
    // Creates or truncates the file and writes `len` bytes; closed (on flash) when it returns.
    int (*write)(void *ctx, const char *path, const void *data, size_t len);
    // Renames a file, atomically replacing `to` if it exists (LittleFS and POSIX both guarantee this).
    int (*rename)(void *ctx, const char *from, const char *to);
    // Removes a file or an empty directory. A missing path is not an error.
    int (*remove)(void *ctx, const char *path);
    // Creates a directory. An existing directory is not an error.
    int (*mkdir)(void *ctx, const char *path);
    // Calls `cb` for every entry of a directory ("" = the root), except "." and "..".
    int (*list)(void *ctx, const char *dir, deck_fs_entry_cb cb, void *arg);
} deck_fs_t;

typedef struct {
    char root[160];
} deck_fs_posix_t;

// `root` is a directory that exists, e.g. "/littlefs/deck" on the device or a temp directory in tests.
// Returns 0, or -1 if `root` is too long.
int deck_fs_posix_init(deck_fs_t *fs, deck_fs_posix_t *state, const char *root);

#ifdef __cplusplus
}
#endif
