#include "deck_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck_alloc.h"
#include "hw/log.h"
#include "pb_decode.h"
#include "pb_encode.h"

#define MANIFEST "layout"
#define MANIFEST_TMP "layout.tmp"
#define SETTINGS "settings"
#define SETTINGS_TMP "settings.tmp"
#define MANIFEST_MAGIC "DPL1"
#define MANIFEST_MAX 2048
#define SETTINGS_MAX 256
#define ICON_DIR "icons"
#define ICON_TMP "icons/upload.tmp"

// ---- CRC32 (IEEE, as zlib) -----------------------------------------------------------------------------------------

// Running form: start with 0, feed the pieces in order; the result equals the CRC of all bytes at once.
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint32_t crc32(const uint8_t *data, size_t len) { return crc32_update(0, data, len); }

static void put_u32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// ---- Files: payload + CRC32 trailer ----------------------------------------------------------------------------------

static bool write_with_crc(deck_store_t *s, const char *path, uint8_t *buf, size_t len) {
    put_u32(buf + len, crc32(buf, len));  // buf has room for 4 more bytes
    s->writes++;
    return s->fs->write(s->fs->ctx, path, buf, len + 4) == 0;
}

// Reads a file and checks its CRC. Returns the payload length, or -1 (missing: *missing = true).
static long read_with_crc(const deck_store_t *s, const char *path, size_t max, uint8_t **buf, bool *missing) {
    size_t len = 0;
    int rc = s->fs->read(s->fs->ctx, path, max + 4, buf, &len);
    *missing = rc == DECK_FS_NOT_FOUND;
    if (rc != 0) return -1;
    if (len < 4 || get_u32(*buf + len - 4) != crc32(*buf, len - 4)) {
        free(*buf);
        *buf = NULL;
        return -1;
    }
    return (long)(len - 4);
}

static bool encode_with_crc(deck_store_t *s, const char *path, const pb_msgdesc_t *fields, const void *msg,
                            size_t max) {
    size_t size = 0;
    if (!pb_get_encoded_size(&size, fields, msg) || size > max) return false;
    uint8_t *buf = deck_big_alloc(size + 4);
    if (!buf) return false;
    pb_ostream_t os = pb_ostream_from_buffer(buf, size);
    bool ok = pb_encode(&os, fields, msg) && write_with_crc(s, path, buf, size);
    free(buf);
    return ok;
}

// ---- Directories ---------------------------------------------------------------------------------------------------

typedef struct {
    char names[DECK_MAX_PAGES + 8][16];
    bool is_dir[DECK_MAX_PAGES + 8];
    int count;
} entries_t;

static void collect(void *arg, const char *name, bool is_dir) {
    entries_t *e = arg;
    if (e->count < (int)(sizeof(e->names) / sizeof(e->names[0])) && strlen(name) < sizeof(e->names[0])) {
        strcpy(e->names[e->count], name);
        e->is_dir[e->count++] = is_dir;
    }
}

static void gen_dir(char *out, size_t size, uint32_t gen) { snprintf(out, size, "l%lu", (unsigned long)gen); }

static void page_path(char *out, size_t size, uint32_t gen, uint16_t index) {
    snprintf(out, size, "l%lu/p%u", (unsigned long)gen, (unsigned)index);
}

// Removes a generation directory and its page files (best effort; leftovers are removed at the next boot).
static void remove_gen(deck_store_t *s, uint32_t gen) {
    char dir[16], path[32];
    gen_dir(dir, sizeof(dir), gen);
    entries_t e = {0};
    if (s->fs->list(s->fs->ctx, dir, collect, &e) == 0) {
        for (int i = 0; i < e.count; i++) {
            snprintf(path, sizeof(path), "%s/%s", dir, e.names[i]);
            s->fs->remove(s->fs->ctx, path);
        }
    }
    s->fs->remove(s->fs->ctx, dir);
}

// "l<number>" -> number, else 0
static uint32_t parse_gen(const char *name) {
    if (name[0] != 'l' || !name[1]) return 0;
    char *end = NULL;
    unsigned long v = strtoul(name + 1, &end, 10);
    return *end ? 0 : (uint32_t)v;
}

// ---- Manifest ------------------------------------------------------------------------------------------------------

static size_t put_str(uint8_t *p, const char *str) {
    size_t n = strlen(str);
    p[0] = (uint8_t)n;
    memcpy(p + 1, str, n);
    return n + 1;
}

static bool get_str(const uint8_t **p, const uint8_t *end, char *out, size_t size) {
    if (*p >= end || (size_t)**p >= size || *p + 1 + **p > end) return false;
    size_t n = **p;
    memcpy(out, *p + 1, n);
    out[n] = 0;
    *p += n + 1;
    return true;
}

void deck_manifest_free(deck_manifest_t *m) {
    free(m->page_ids);
    memset(m, 0, sizeof(*m));
}

static bool copy_manifest(deck_manifest_t *dst, const deck_manifest_t *src) {
    deck_page_id_t *ids = malloc(sizeof(deck_page_id_t) * (src->page_count ? src->page_count : 1));
    if (!ids) return false;
    memcpy(ids, src->page_ids, sizeof(deck_page_id_t) * src->page_count);
    deck_manifest_free(dst);
    *dst = *src;
    dst->page_ids = ids;
    return true;
}

static bool parse_manifest(const uint8_t *buf, size_t len, uint32_t *gen, deck_manifest_t *m) {
    const uint8_t *p = buf, *end = buf + len;
    memset(m, 0, sizeof(*m));
    if (len < 14 || memcmp(p, MANIFEST_MAGIC, 4) != 0) return false;
    *gen = get_u32(p + 4);
    m->revision = get_u32(p + 8);
    m->page_count = (uint16_t)(p[12] | p[13] << 8);
    p += 14;
    if (*gen == 0 || m->page_count == 0 || m->page_count > DECK_MAX_PAGES) return false;
    if (!get_str(&p, end, m->layout_id, sizeof(m->layout_id)) ||
        !get_str(&p, end, m->start_page_id, sizeof(m->start_page_id)))
        return false;
    m->page_ids = malloc(sizeof(deck_page_id_t) * m->page_count);
    if (!m->page_ids) return false;
    for (uint16_t i = 0; i < m->page_count; i++) {
        if (!get_str(&p, end, m->page_ids[i], DECK_ID_SIZE)) {
            deck_manifest_free(m);
            return false;
        }
    }
    if (p + 1 == end && *p < 4) {
        m->rotation = (uint16_t)(*p++ * 90);  // older files: rotation byte only
    } else if (p + 2 <= end && p[0] < 4 && p[1] <= deckpult_v0_PageTransition_PAGE_TRANSITION_NONE) {
        m->rotation = (uint16_t)(*p++ * 90);
        m->transition = *p++;
        if (!get_str(&p, end, m->wallpaper, sizeof(m->wallpaper))) {
            deck_manifest_free(m);
            return false;
        }
    }
    if (p == end) return true;
    deck_manifest_free(m);
    return false;
}

static bool write_manifest(deck_store_t *s, uint32_t gen, const deck_manifest_t *m) {
    uint8_t *buf = malloc(MANIFEST_MAX + 4);
    if (!buf) return false;
    uint8_t *p = buf;
    memcpy(p, MANIFEST_MAGIC, 4);
    put_u32(p + 4, gen);
    put_u32(p + 8, m->revision);
    p[12] = (uint8_t)m->page_count;
    p[13] = (uint8_t)(m->page_count >> 8);
    p += 14;
    p += put_str(p, m->layout_id);
    p += put_str(p, m->start_page_id);
    for (uint16_t i = 0; i < m->page_count; i++) p += put_str(p, m->page_ids[i]);
    if (m->wallpaper[0] || m->transition) {
        *p++ = (uint8_t)(m->rotation / 90);
        *p++ = m->transition;
        p += put_str(p, m->wallpaper);
    } else if (m->rotation) {
        *p++ = (uint8_t)(m->rotation / 90);
    }
    bool ok = write_with_crc(s, MANIFEST_TMP, buf, (size_t)(p - buf));
    free(buf);
    // The atomic step: until this rename the old layout is the active one.
    return ok && s->fs->rename(s->fs->ctx, MANIFEST_TMP, MANIFEST) == 0;
}

// ---- Pages ---------------------------------------------------------------------------------------------------------

static bool load_page(const deck_store_t *s, uint32_t gen, uint16_t index, deckpult_v0_Page *out) {
    char path[32];
    uint8_t *buf = NULL;
    bool missing;
    page_path(path, sizeof(path), gen, index);
    memset(out, 0, sizeof(*out));
    long len = read_with_crc(s, path, DECK_MAX_PAGE_FILE, &buf, &missing);
    if (len < 0) return false;
    pb_istream_t is = pb_istream_from_buffer(buf, (size_t)len);
    bool ok = pb_decode(&is, deckpult_v0_Page_fields, out);  // releases what it allocated on failure
    free(buf);
    return ok;
}

bool deck_store_load_page(const deck_store_t *s, uint16_t index, deckpult_v0_Page *out) {
    if (s->gen == 0 || index >= s->manifest.page_count) return false;
    if (!load_page(s, s->gen, index, out)) {
        deck_log("store: page %u of layout '%s' cannot be read", index, s->manifest.layout_id);
        return false;
    }
    return true;
}

// Every page of the manifest must decode and carry the id the manifest lists.
static bool check_pages(const deck_store_t *s) {
    for (uint16_t i = 0; i < s->manifest.page_count; i++) {
        deckpult_v0_Page page;
        if (!load_page(s, s->gen, i, &page)) {
            deck_log("store: page %u of layout '%s' is missing or corrupt", i, s->manifest.layout_id);
            return false;
        }
        bool same = strcmp(page.page_id, s->manifest.page_ids[i]) == 0;
        pb_release(deckpult_v0_Page_fields, &page);
        if (!same) {
            deck_log("store: page %u of layout '%s' does not match the manifest", i, s->manifest.layout_id);
            return false;
        }
    }
    return true;
}

// ---- Icons (declared here, used by open) -----------------------------------------------------------------------------

static void check_icons(deck_store_t *s);

// ---- Open / close --------------------------------------------------------------------------------------------------

void deck_store_open(deck_store_t *s, const deck_fs_t *fs) {
    memset(s, 0, sizeof(*s));
    s->fs = fs;

    uint8_t *buf = NULL;
    bool missing;
    long len = read_with_crc(s, MANIFEST, MANIFEST_MAX, &buf, &missing);
    if (len >= 0 && parse_manifest(buf, (size_t)len, &s->gen, &s->manifest)) {
        if (!check_pages(s)) {
            deck_log("store: dropping the stored layout; using the default layout");
            fs->remove(fs->ctx, MANIFEST);
            deck_manifest_free(&s->manifest);
            s->gen = 0;
        }
    } else {
        s->gen = 0;
        if (!missing) {
            deck_log("store: layout manifest is corrupt; using the default layout");
            fs->remove(fs->ctx, MANIFEST);
        }
    }
    free(buf);

    // Remove what an interrupted upload or commit left behind: other generations and temp files.
    entries_t e = {0};
    fs->list(fs->ctx, "", collect, &e);
    for (int i = 0; i < e.count; i++) {
        uint32_t gen = e.is_dir[i] ? parse_gen(e.names[i]) : 0;
        if (gen && gen != s->gen) {
            deck_log("store: removing leftover layout directory %s", e.names[i]);
            remove_gen(s, gen);
        }
    }
    fs->remove(fs->ctx, MANIFEST_TMP);
    fs->remove(fs->ctx, SETTINGS_TMP);
    check_icons(s);
    if (s->gen) {
        deck_log("store: layout '%s' revision %lu, %u pages", s->manifest.layout_id,
                 (unsigned long)s->manifest.revision, s->manifest.page_count);
    }
}

bool deck_store_unusable(const deck_store_t *s) {
    size_t size;
    return s->gen == 0 && s->fs->size(s->fs->ctx, MANIFEST, &size) == 0;
}

void deck_store_close(deck_store_t *s) {
    deck_manifest_free(&s->manifest);
    s->gen = 0;
    s->stage_gen = 0;
}

// ---- Staging -------------------------------------------------------------------------------------------------------

void deck_store_stage_abort(deck_store_t *s) {
    if (s->stage_gen) remove_gen(s, s->stage_gen);
    s->stage_gen = 0;
}

bool deck_store_stage_begin(deck_store_t *s) {
    deck_store_stage_abort(s);
    uint32_t gen = s->gen + 1 ? s->gen + 1 : 1;
    char dir[16];
    gen_dir(dir, sizeof(dir), gen);
    remove_gen(s, gen);  // left over from an earlier upload that failed while the device kept running
    if (s->fs->mkdir(s->fs->ctx, dir) != 0) return false;
    s->stage_gen = gen;
    return true;
}

bool deck_store_stage_page(deck_store_t *s, uint16_t index, const deckpult_v0_Page *page) {
    char path[32];
    if (!s->stage_gen) return false;
    page_path(path, sizeof(path), s->stage_gen, index);
    return encode_with_crc(s, path, deckpult_v0_Page_fields, page, DECK_MAX_PAGE_FILE);
}

bool deck_store_commit(deck_store_t *s, const deck_manifest_t *m) {
    if (!s->stage_gen || m->page_count == 0 || m->page_count > DECK_MAX_PAGES) return false;
    deck_manifest_t copy = {0};
    if (!copy_manifest(&copy, m)) return false;
    if (!write_manifest(s, s->stage_gen, m)) {
        s->fs->remove(s->fs->ctx, MANIFEST_TMP);
        deck_store_stage_abort(s);
        deck_manifest_free(&copy);
        return false;
    }
    uint32_t old = s->gen;
    deck_manifest_free(&s->manifest);
    s->manifest = copy;
    s->gen = s->stage_gen;
    s->stage_gen = 0;
    if (old) remove_gen(s, old);
    return true;
}

// ---- Settings ------------------------------------------------------------------------------------------------------

bool deck_store_load_settings(deck_store_t *s, deckpult_v0_SettingsUpdate *out) {
    uint8_t *buf = NULL;
    bool missing;
    long len = read_with_crc(s, SETTINGS, SETTINGS_MAX, &buf, &missing);
    if (len < 0) {
        if (!missing) deck_log("store: settings file is corrupt; using the default settings");
        return false;
    }
    deckpult_v0_SettingsUpdate settings = deckpult_v0_SettingsUpdate_init_zero;
    pb_istream_t is = pb_istream_from_buffer(buf, (size_t)len);
    bool ok = pb_decode(&is, deckpult_v0_SettingsUpdate_fields, &settings);
    free(buf);
    if (!ok) {
        deck_log("store: settings file does not decode; using the default settings");
        return false;
    }
    *out = settings;
    return true;
}

bool deck_store_save_settings(deck_store_t *s, const deckpult_v0_SettingsUpdate *settings) {
    return encode_with_crc(s, SETTINGS_TMP, deckpult_v0_SettingsUpdate_fields, settings, SETTINGS_MAX) &&
           s->fs->rename(s->fs->ctx, SETTINGS_TMP, SETTINGS) == 0;
}

// ---- Page read-back ------------------------------------------------------------------------------------------------

bool deck_store_page_size(const deck_store_t *s, uint16_t index, size_t *len) {
    char path[32];
    size_t size = 0;
    if (s->gen == 0 || index >= s->manifest.page_count) return false;
    page_path(path, sizeof(path), s->gen, index);
    if (s->fs->size(s->fs->ctx, path, &size) != 0 || size < 4 || size > DECK_MAX_PAGE_FILE + 4) return false;
    *len = size - 4;
    return true;
}

bool deck_store_page_read(const deck_store_t *s, uint16_t index, uint8_t *out, size_t len) {
    char path[32];
    size_t got = 0;
    if (s->gen == 0 || index >= s->manifest.page_count) return false;
    page_path(path, sizeof(path), s->gen, index);
    if (s->fs->read_at(s->fs->ctx, path, 0, out, len + 4, &got) != 0 || got != len + 4 ||
        get_u32(out + len) != crc32(out, len)) {
        deck_log("store: page %u of layout '%s' cannot be read back", index, s->manifest.layout_id);
        return false;
    }
    return true;
}

// ---- Icons ---------------------------------------------------------------------------------------------------------

bool deck_icon_id_valid(const char *id) {
    if (strncmp(id, "i-", 2) != 0 || strlen(id) != DECK_ICON_ID_LEN) return false;
    for (const char *p = id + 2; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return false;
    return true;
}

static void icon_path(char *out, size_t size, const char *id) { snprintf(out, size, ICON_DIR "/%s", id); }

bool deck_store_icon_write(deck_store_t *s, bool first, const uint8_t *data, size_t len) {
    if (first) s->icon_crc = 0;
    s->icon_crc = crc32_update(s->icon_crc, data, len);
    s->writes++;
    if (first && s->fs->mkdir(s->fs->ctx, ICON_DIR) != 0) return false;
    int rc = first ? s->fs->write(s->fs->ctx, ICON_TMP, data, len) : s->fs->append(s->fs->ctx, ICON_TMP, data, len);
    if (rc != 0) s->fs->remove(s->fs->ctx, ICON_TMP);
    return rc == 0;
}

bool deck_store_icon_commit(deck_store_t *s, const char *id) {
    char path[40];
    uint8_t crc[4];
    put_u32(crc, s->icon_crc);
    icon_path(path, sizeof(path), id);
    s->writes++;
    // Until the rename, a power loss leaves only the temp file (removed at boot): never half an icon under its id.
    if (s->fs->append(s->fs->ctx, ICON_TMP, crc, sizeof(crc)) == 0 && s->fs->rename(s->fs->ctx, ICON_TMP, path) == 0)
        return true;
    s->fs->remove(s->fs->ctx, ICON_TMP);
    return false;
}

void deck_store_icon_abort(deck_store_t *s) { s->fs->remove(s->fs->ctx, ICON_TMP); }

bool deck_store_icon_read(const deck_store_t *s, const char *id, size_t offset, uint8_t *out, size_t max, size_t *n,
                          size_t *total) {
    char path[40];
    size_t size = 0;
    *n = *total = 0;
    if (!deck_icon_id_valid(id)) return false;
    icon_path(path, sizeof(path), id);
    if (s->fs->size(s->fs->ctx, path, &size) != 0 || size < 4) return false;
    *total = size - 4;
    if (offset >= *total) return false;
    size_t want = *total - offset < max ? *total - offset : max;
    return s->fs->read_at(s->fs->ctx, path, offset, out, want, n) == 0 && *n == want;
}

bool deck_store_icon_load(const deck_store_t *s, const char *id, uint8_t **data, size_t *len) {
    char path[40];
    bool missing;
    *data = NULL;
    *len = 0;
    if (!deck_icon_id_valid(id)) return false;
    icon_path(path, sizeof(path), id);
    long n = read_with_crc(s, path, DECK_ICON_MAX_FILE, data, &missing);
    if (n < 0) return false;
    *len = (size_t)n;
    return true;
}

void deck_store_icon_remove(deck_store_t *s, const char *id) {
    char path[40];
    if (!deck_icon_id_valid(id)) return;
    icon_path(path, sizeof(path), id);
    s->fs->remove(s->fs->ctx, path);
}

typedef struct {
    deck_icon_cb cb;
    void *arg;
} icon_walk_t;

static void icon_entry(void *arg, const char *name, bool is_dir) {
    icon_walk_t *w = arg;
    if (!is_dir && deck_icon_id_valid(name)) w->cb(w->arg, name);
}

void deck_store_icons(const deck_store_t *s, deck_icon_cb cb, void *arg) {
    icon_walk_t w = {cb, arg};
    s->fs->list(s->fs->ctx, ICON_DIR, icon_entry, &w);
}

// Names to remove, collected while listing (a directory is not changed while it is being read).
typedef struct {
    const deck_store_t *s;
    char (*names)[DECK_ICON_ID_LEN + 8];
    size_t count, cap;
    uint32_t good;
} icon_check_t;

static void remember(icon_check_t *c, const char *name) {
    if (c->count == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 8;
        void *grown = realloc(c->names, cap * sizeof(c->names[0]));
        if (!grown) return;  // out of memory: this one stays until the next boot
        c->names = grown;
        c->cap = cap;
    }
    snprintf(c->names[c->count++], sizeof(c->names[0]), "%s", name);
}

static void check_icon_entry(void *arg, const char *name, bool is_dir) {
    icon_check_t *c = arg;
    uint8_t *data = NULL;
    size_t len = 0;
    if (is_dir || strlen(name) >= sizeof(c->names[0])) {
        deck_log("store: unexpected entry icons/%s; left alone", name);
        return;
    }
    if (strcmp(name, "upload.tmp") == 0) {
        remember(c, name);  // an upload that power loss interrupted; the host sends the icon again
    } else if (!deck_icon_id_valid(name)) {
        deck_log("store: icons/%s is not an icon; removing it", name);
        remember(c, name);
    } else if (!deck_store_icon_load(c->s, name, &data, &len)) {
        deck_log("store: icon %s is corrupt; removing it", name);
        remember(c, name);
    } else {
        c->good++;
    }
    free(data);
}

// At boot: every icon must read back with its CRC; anything else in icons/ goes.
// The icon directory is made by the first icon upload, so a deck that never got one writes nothing for icons.
static void check_icons(deck_store_t *s) {
    icon_check_t c = {.s = s};
    s->fs->list(s->fs->ctx, ICON_DIR, check_icon_entry, &c);
    char path[48];
    for (size_t i = 0; i < c.count; i++) {
        snprintf(path, sizeof(path), ICON_DIR "/%s", c.names[i]);
        s->fs->remove(s->fs->ctx, path);
    }
    free(c.names);
    if (c.good) deck_log("store: %lu icons", (unsigned long)c.good);
}
