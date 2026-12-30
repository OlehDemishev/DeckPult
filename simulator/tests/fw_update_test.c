// Firmware update logic (firmware/src/update/fw_update.c) with a real ECDSA signature and a flash in memory: a good update, every
// reason to refuse one, a flash that fails at each step, and an update that ends at any point. Whatever happens, the
// slot becomes the next to start only after its whole content was checked.
#include "test_util.h"

#include "mbedtls/ecdsa.h"
#include "mbedtls/sha256.h"
#include "update/fw_trial.h"
#include "update/fw_update.h"

#define SLOT 20000
#define PROBLEM(name) deckpult_v0_FirmwareProblem_FIRMWARE_PROBLEM_##name
#define STATE(name) deckpult_v0_FirmwareState_FIRMWARE_STATE_##name

typedef struct {
    uint8_t flash[SLOT];
    int steps, fail_at;  // the step (begin, write, read, activate) that fails; 0 = none
    int begun, activated, abandoned;
    int damage_at;       // flips a byte there when the image is written; -1 = none
} slot_t;

static bool step(slot_t *s) { return ++s->steps != s->fail_at; }
static bool slot_begin(void *ctx, uint32_t size) {
    slot_t *s = ctx;
    CHECK(size <= SLOT);
    s->begun++;
    memset(s->flash, 0xff, SLOT);
    return step(s);
}
static bool slot_write(void *ctx, uint32_t offset, const uint8_t *data, size_t len) {
    slot_t *s = ctx;
    CHECK(offset + len <= SLOT);
    if (!step(s)) return false;
    memcpy(s->flash + offset, data, len);
    if (s->damage_at >= (int)offset && s->damage_at < (int)(offset + len)) s->flash[s->damage_at] ^= 1;
    return true;
}
static bool slot_read(void *ctx, uint32_t offset, uint8_t *out, size_t len) {
    slot_t *s = ctx;
    CHECK(offset + len <= SLOT);
    memcpy(out, s->flash + offset, len);
    return step(s);
}
static bool slot_activate(void *ctx) {
    slot_t *s = ctx;
    if (!step(s)) return false;
    s->activated++;
    return true;
}
static void slot_abandon(void *ctx) { ((slot_t *)ctx)->abandoned++; }

// ---- Test keys, made on every run (a fixed sequence, so runs are alike) -----------------------------------------------

typedef struct {
    mbedtls_ecp_group group;
    mbedtls_mpi d;
    mbedtls_ecp_point q;
    uint8_t pub[FW_PUBLIC_KEY_SIZE];
} test_key_t;

static int test_random(void *ctx, unsigned char *out, size_t len) {
    uint32_t *x = ctx;
    for (size_t i = 0; i < len; i++) {
        *x = *x * 1664525u + 1013904223u;
        out[i] = (unsigned char)(*x >> 24);
    }
    return 0;
}

static void key_make(test_key_t *k, uint32_t seed) {
    size_t n = 0;
    mbedtls_ecp_group_init(&k->group);
    mbedtls_mpi_init(&k->d);
    mbedtls_ecp_point_init(&k->q);
    CHECK(mbedtls_ecp_group_load(&k->group, MBEDTLS_ECP_DP_SECP256R1) == 0);
    CHECK(mbedtls_ecp_gen_keypair(&k->group, &k->d, &k->q, test_random, &seed) == 0);
    CHECK(mbedtls_ecp_point_write_binary(&k->group, &k->q, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, k->pub, sizeof(k->pub)) == 0);
}

static void key_free(test_key_t *k) {
    mbedtls_ecp_point_free(&k->q);
    mbedtls_mpi_free(&k->d);
    mbedtls_ecp_group_free(&k->group);
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void sign(test_key_t *k, uint8_t h[FW_HEADER_SIZE]) {
    uint8_t hash[32];
    uint32_t seed = 99;
    mbedtls_mpi r, s;
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    mbedtls_sha256(h, FW_SIGNED_SIZE, hash, 0);
    CHECK(mbedtls_ecdsa_sign(&k->group, &r, &s, &k->d, hash, 32, test_random, &seed) == 0);
    mbedtls_mpi_write_binary(&r, h + 128, 32);
    mbedtls_mpi_write_binary(&s, h + 160, 32);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
}

// ---- A deck -------------------------------------------------------------------------------------------------------------

static test_key_t g_key, g_spare, g_other;
static uint8_t g_keys[2][FW_PUBLIC_KEY_SIZE];
static uint8_t g_image[10000];  // two full chunks and a part of one

typedef struct {
    slot_t slot;
    fw_update_t u;
} world_t;

static void world(world_t *w) {
    memset(w, 0, sizeof(*w));
    w->slot.damage_at = -1;
    const fw_update_io_t io = {&w->slot, SLOT, slot_begin, slot_write, slot_read, slot_activate, slot_abandon};
    fw_update_init(&w->u, &io, "board-a", "1.2.3", g_keys, 2);
}

static void header(uint8_t h[FW_HEADER_SIZE], const char *board, const char *version, uint32_t size) {
    memset(h, 0, FW_HEADER_SIZE);
    memcpy(h, "DPFW", 4);
    put32(h + 4, FW_FORMAT);
    put32(h + 8, size);
    memcpy(h + 12, board, strlen(board));
    memcpy(h + 60, version, strlen(version));
    mbedtls_sha256(g_image, sizeof(g_image), h + 84, 0);
}

static deckpult_v0_FirmwareStatus send(world_t *w, deckpult_v0_Envelope *e) {
    deckpult_v0_FirmwareStatus a;
    CHECK(fw_update_message(&w->u, e, true, &a));
    CHECK((a.state == STATE(REFUSED)) == (a.problem != PROBLEM(UNSPECIFIED)));
    return a;
}

static deckpult_v0_FirmwareStatus send_begin(world_t *w, const uint8_t *h, size_t len) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_firmware_begin_tag;
    e.body.firmware_begin.header.size = (pb_size_t)len;
    memcpy(e.body.firmware_begin.header.bytes, h, len);
    return send(w, &e);
}

static deckpult_v0_FirmwareStatus send_chunk(world_t *w, uint32_t offset, const uint8_t *data, size_t len) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_firmware_chunk_tag;
    e.body.firmware_chunk.offset = offset;
    e.body.firmware_chunk.data = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(len));
    e.body.firmware_chunk.data->size = (pb_size_t)len;
    memcpy(e.body.firmware_chunk.data->bytes, data, len);
    deckpult_v0_FirmwareStatus a = send(w, &e);
    free(e.body.firmware_chunk.data);
    return a;
}

static deckpult_v0_FirmwareStatus send_finish(world_t *w) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_firmware_finish_tag;
    return send(w, &e);
}

// The whole update as the app sends it; stops at the first refusal.
static deckpult_v0_FirmwareStatus update(world_t *w, const uint8_t *h) {
    deckpult_v0_FirmwareStatus a = send_begin(w, h, FW_HEADER_SIZE);
    while (a.state == STATE(RECEIVING) && a.written < sizeof(g_image)) {
        size_t n = sizeof(g_image) - a.written < FW_CHUNK_MAX ? sizeof(g_image) - a.written : FW_CHUNK_MAX;
        a = send_chunk(w, a.written, g_image + a.written, n);
    }
    return a.state == STATE(RECEIVING) ? send_finish(w) : a;
}

static void check_refused_header(const uint8_t *h, deckpult_v0_FirmwareProblem problem) {
    world_t w;
    world(&w);
    CHECK(send_begin(&w, h, FW_HEADER_SIZE).problem == problem);
    CHECK(w.slot.begun == 0 && !w.u.active);  // refused before anything is erased
}

static void test_good(void) {
    world_t w;
    uint8_t h[FW_HEADER_SIZE];
    const char *versions[] = {"1.2.4", "1.2.3", "2.0.0-dev"};
    for (int i = 0; i < 3; i++) {
        world(&w);
        header(h, "board-a", versions[i], sizeof(g_image));
        sign(i == 1 ? &g_spare : &g_key, h);
        deckpult_v0_FirmwareStatus a = update(&w, h);
        CHECK(a.state == STATE(RESTARTING) && a.written == sizeof(g_image));
        CHECK(w.u.restart && w.slot.activated == 1 && w.slot.abandoned == 0);
        CHECK(memcmp(w.slot.flash, g_image, sizeof(g_image)) == 0);
        CHECK(send_begin(&w, h, FW_HEADER_SIZE).state == STATE(REFUSED));  // nothing more before the restart
        CHECK(w.slot.begun == 1);
    }
}

static void test_headers(void) {
    uint8_t h[FW_HEADER_SIZE];
    header(h, "board-a", "1.3.0", sizeof(g_image));
    check_refused_header(h, PROBLEM(BAD_SIGNATURE));  // not signed
    sign(&g_other, h);
    check_refused_header(h, PROBLEM(BAD_SIGNATURE));  // signed by somebody else
    sign(&g_key, h);
    for (int i = 4; i < FW_HEADER_SIZE; i++) {  // every byte counts
        h[i] ^= 0x10;
        check_refused_header(h, PROBLEM(BAD_SIGNATURE));
        h[i] ^= 0x10;
    }
    h[0] = 'X';
    check_refused_header(h, PROBLEM(BAD_HEADER));
    header(h, "board-b", "1.3.0", sizeof(g_image));
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(WRONG_BOARD));
    header(h, "board-a", "1.2.2", sizeof(g_image));
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(OLDER));
    header(h, "board-a", "new", sizeof(g_image));
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(BAD_HEADER));
    header(h, "board-a", "1.3.0", 0);
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(BAD_HEADER));
    header(h, "board-a", "1.3.0", SLOT + 1);
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(TOO_LARGE));
    header(h, "board-a", "1.3.0", sizeof(g_image));
    put32(h + 4, FW_FORMAT + 1);
    sign(&g_key, h);
    check_refused_header(h, PROBLEM(BAD_HEADER));
    world_t w;
    world(&w);
    CHECK(send_begin(&w, h, FW_HEADER_SIZE - 1).problem == PROBLEM(BAD_HEADER));
}

static void test_order(void) {
    world_t w;
    uint8_t h[FW_HEADER_SIZE], big[FW_CHUNK_MAX + 1] = {0};
    header(h, "board-a", "1.3.0", sizeof(g_image));
    sign(&g_key, h);
    world(&w);
    CHECK(send_chunk(&w, 0, g_image, 10).problem == PROBLEM(UNEXPECTED));  // no FirmwareBegin
    CHECK(send_finish(&w).problem == PROBLEM(UNEXPECTED));
    const struct { uint32_t offset; size_t len; } bad[] = {{4095, 10}, {4097, 10}, {0, 10}, {4096, 0}, {4096, FW_CHUNK_MAX + 1}};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        world(&w);
        send_begin(&w, h, FW_HEADER_SIZE);
        CHECK(send_chunk(&w, 0, g_image, 4096).written == 4096);
        CHECK(send_chunk(&w, bad[i].offset, big, bad[i].len).problem == PROBLEM(UNEXPECTED));
        CHECK(!w.u.active && w.slot.abandoned == 1);
        CHECK(send_chunk(&w, 4096, g_image + 4096, 10).problem == PROBLEM(UNEXPECTED));  // over: start again
        CHECK(update(&w, h).state == STATE(RESTARTING));
    }
    world(&w);  // more than the header said
    send_begin(&w, h, FW_HEADER_SIZE);
    send_chunk(&w, 0, g_image, 4096);
    send_chunk(&w, 4096, g_image + 4096, 4096);
    CHECK(send_chunk(&w, 8192, big, sizeof(g_image) - 8192 + 1).problem == PROBLEM(UNEXPECTED));
    world(&w);  // finished too early
    send_begin(&w, h, FW_HEADER_SIZE);
    send_chunk(&w, 0, g_image, 4096);
    CHECK(send_finish(&w).problem == PROBLEM(UNEXPECTED) && w.slot.activated == 0);
}

static void test_not_allowed(void) {
    world_t w;
    uint8_t h[FW_HEADER_SIZE];
    header(h, "board-a", "1.3.0", sizeof(g_image));
    sign(&g_key, h);
    world(&w);
    send_begin(&w, h, FW_HEADER_SIZE);
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    deckpult_v0_FirmwareStatus a;
    e.which_body = deckpult_v0_Envelope_firmware_finish_tag;
    CHECK(fw_update_message(&w.u, &e, false, &a) && a.problem == PROBLEM(UNEXPECTED));
    CHECK(w.u.active);  // a message over another link does not end the update over USB
    e.which_body = deckpult_v0_Envelope_ping_tag;
    CHECK(!fw_update_message(&w.u, &e, true, &a));
    w.u.key_count = 0;  // a build without a key takes no updates
    CHECK(!fw_update_possible(&w.u) && send_begin(&w, h, FW_HEADER_SIZE).state == STATE(REFUSED));
}

static void test_failures(void) {
    world_t w;
    uint8_t h[FW_HEADER_SIZE];
    header(h, "board-a", "1.3.0", sizeof(g_image));
    sign(&g_key, h);
    world(&w);
    update(&w, h);
    int steps = w.slot.steps;
    CHECK(steps == 1 + 3 + 3 + 1);
    for (int i = 1; i <= steps; i++) {
        world(&w);
        w.slot.fail_at = i;
        CHECK(update(&w, h).problem == (i == steps ? PROBLEM(BAD_IMAGE) : PROBLEM(FLASH)));
        CHECK(w.slot.activated == 0 && !w.u.restart && !w.u.active);
        CHECK(update(&w, h).state == STATE(RESTARTING));  // the next try works
    }
    const int damage[] = {0, 5000, sizeof(g_image) - 1};
    for (int i = 0; i < 3; i++) {
        world(&w);
        w.slot.damage_at = damage[i];
        CHECK(update(&w, h).problem == PROBLEM(BAD_IMAGE));
        CHECK(w.slot.activated == 0 && w.slot.abandoned == 1);
    }
    for (uint32_t cut = 0; cut <= 3; cut++) {  // the cable is pulled after `cut` chunks
        world(&w);
        send_begin(&w, h, FW_HEADER_SIZE);
        for (uint32_t i = 0; i < cut; i++)
            send_chunk(&w, i * 4096, g_image + i * 4096, i < 2 ? 4096 : sizeof(g_image) - 8192);
        fw_update_stop(&w.u);
        fw_update_stop(&w.u);
        CHECK(w.slot.activated == 0 && w.slot.abandoned == 1);
        CHECK(send_finish(&w).problem == PROBLEM(UNEXPECTED));
        CHECK(update(&w, h).state == STATE(RESTARTING));
    }
}

static void test_silence(void) {
    world_t w;
    uint8_t h[FW_HEADER_SIZE];
    header(h, "board-a", "1.3.0", sizeof(g_image));
    sign(&g_key, h);
    world(&w);
    CHECK(!fw_update_poll(&w.u, 5));  // nothing to end
    uint32_t now = UINT32_MAX - 1000;
    send_begin(&w, h, FW_HEADER_SIZE);
    CHECK(!fw_update_poll(&w.u, now));
    CHECK(!fw_update_poll(&w.u, now + FW_SILENCE_MS - 1));
    send_chunk(&w, 0, g_image, 4096);
    now += FW_SILENCE_MS;
    CHECK(!fw_update_poll(&w.u, now));
    CHECK(!fw_update_poll(&w.u, now + FW_SILENCE_MS - 1));
    CHECK(fw_update_poll(&w.u, now + FW_SILENCE_MS) && !w.u.active && w.slot.abandoned == 1);
    CHECK(!fw_update_poll(&w.u, now + 2 * FW_SILENCE_MS));
    CHECK(update(&w, h).state == STATE(RESTARTING));
}

static void test_versions(void) {
    int r = 9;
    CHECK(fw_version_compare("0.0.0", "0.0.0", &r) && r == 0);
    CHECK(fw_version_compare("1.10.0", "1.9.9", &r) && r > 0);
    CHECK(fw_version_compare("0.9.9", "1.0.0-dev", &r) && r < 0);
    CHECK(fw_version_compare("1.0.0-dev", "1.0.0", &r) && r == 0);
    const char *bad[] = {"", "1", "1.2", "1.2.", "1.2.3.4", "1.2.3x", "v1.2.3", "1..3", "1.2.123456", "-1.2.3"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) CHECK(!fw_version_compare(bad[i], "1.0.0", &r));
}

static void test_trial(void) {
    for (int broken = 0; broken < 16; broken++) {  // each combination of parts that did not start
        fw_health_t h = {!(broken & 1), !(broken & 2), !(broken & 4), !(broken & 8)};
        const uint32_t starts[] = {0, 1, 3000, 3001, UINT32_MAX - 1, UINT32_MAX};  // even, odd, about to wrap around
        for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
            fw_trial_clock_t c = {0};
            CHECK(fw_trial_decide(&c, &h, starts[i]) == (broken ? FW_TRIAL_GO_BACK : FW_TRIAL_WAIT));
            CHECK(fw_trial_decide(&c, &h, starts[i]) == (broken ? FW_TRIAL_GO_BACK : FW_TRIAL_WAIT));
            CHECK(fw_trial_decide(&c, &h, starts[i] + FW_TRIAL_MS - 1) == (broken ? FW_TRIAL_GO_BACK : FW_TRIAL_WAIT));
            CHECK(fw_trial_decide(&c, &h, starts[i] + FW_TRIAL_MS) == (broken ? FW_TRIAL_GO_BACK : FW_TRIAL_KEEP));
        }
    }
}

// "fw_update_test <update file> <public key>": does this firmware take the file? For sign_firmware_test.sh.
static int check_file(const char *file, const char *key) {
    size_t size = 0, key_size = 0;
    uint8_t *data = read_bytes(file, &size), *pub = read_bytes(key, &key_size);
    if (!data || !pub || key_size != FW_PUBLIC_KEY_SIZE || size <= FW_HEADER_SIZE) return 2;
    memcpy(g_keys[0], pub, FW_PUBLIC_KEY_SIZE);
    memcpy(g_keys[1], pub, FW_PUBLIC_KEY_SIZE);
    world_t w;
    world(&w);
    deckpult_v0_FirmwareStatus a = send_begin(&w, data, FW_HEADER_SIZE);
    for (size_t at = FW_HEADER_SIZE; a.state == STATE(RECEIVING) && at < size; at += FW_CHUNK_MAX)
        a = send_chunk(&w, a.written, data + at, size - at < FW_CHUNK_MAX ? size - at : FW_CHUNK_MAX);
    if (a.state == STATE(RECEIVING)) a = send_finish(&w);
    printf("state %d, problem %d, %lu bytes\n", (int)a.state, (int)a.problem, (unsigned long)a.written);
    free(pub);
    free(data);
    return a.state == STATE(RESTARTING) ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 3) return check_file(argv[1], argv[2]);
    g_quiet_log = true;
    key_make(&g_key, 1);
    key_make(&g_spare, 2);
    key_make(&g_other, 3);
    memcpy(g_keys[0], g_key.pub, FW_PUBLIC_KEY_SIZE);
    memcpy(g_keys[1], g_spare.pub, FW_PUBLIC_KEY_SIZE);
    for (size_t i = 0; i < sizeof(g_image); i++) g_image[i] = (uint8_t)(i * 31 + i / 256);
    test_good();
    test_headers();
    test_order();
    test_not_allowed();
    test_failures();
    test_silence();
    test_versions();
    test_trial();
    key_free(&g_key);
    key_free(&g_spare);
    key_free(&g_other);
    return test_summary("fw_update_test");
}
