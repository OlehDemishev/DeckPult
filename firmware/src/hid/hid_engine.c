#include "hid_engine.h"

#include <string.h>

#include "hw/log.h"

typedef enum { STEP_KEYS, STEP_CONSUMER, STEP_WAIT } step_type_t;

// Hotkey.modifiers (proto: ctrl=1, shift=2, alt=4, gui=8) are the left-hand bits of the HID modifier byte.
#define PROTO_MODIFIERS 0x0F
#define MOD_LEFT_SHIFT 0x02
// Keyboard page 0x07 (HID Usage Tables 1.5, section 10): keys 0x04..0xDD, modifiers 0xE0..0xE7.
#define USAGE_FIRST_KEY 0x04
#define USAGE_LAST_KEY 0xDD
#define USAGE_FIRST_MODIFIER 0xE0
#define USAGE_LAST_MODIFIER 0xE7
#define USAGE_ENTER 0x28
#define USAGE_TAB 0x2B
#define USAGE_SPACE 0x2C

// ---- US layout ---------------------------------------------------------------------------------------------------
// HID Usage Tables 1.5, section 10, with the US legends: '1'..'0' are 0x1E..0x27, punctuation 0x2D..0x38.

static const struct {
    char plain, shifted;
    uint8_t usage;
} k_us_punct[] = {
    {'1', '!', 0x1E}, {'2', '@', 0x1F}, {'3', '#', 0x20}, {'4', '$', 0x21}, {'5', '%', 0x22},
    {'6', '^', 0x23}, {'7', '&', 0x24}, {'8', '*', 0x25}, {'9', '(', 0x26}, {'0', ')', 0x27},
    {'-', '_', 0x2D}, {'=', '+', 0x2E}, {'[', '{', 0x2F}, {']', '}', 0x30}, {'\\', '|', 0x31},
    {';', ':', 0x33}, {'\'', '"', 0x34}, {'`', '~', 0x35}, {',', '<', 0x36}, {'.', '>', 0x37},
    {'/', '?', 0x38},
};

bool hid_us_key(char c, uint8_t *usage, uint8_t *modifiers) {
    *modifiers = 0;
    if (c >= 'a' && c <= 'z') {
        *usage = (uint8_t)(USAGE_FIRST_KEY + (c - 'a'));
        return true;
    }
    if (c >= 'A' && c <= 'Z') {
        *usage = (uint8_t)(USAGE_FIRST_KEY + (c - 'A'));
        *modifiers = MOD_LEFT_SHIFT;
        return true;
    }
    switch (c) {
        case ' ': *usage = USAGE_SPACE; return true;
        case '\n': *usage = USAGE_ENTER; return true;
        case '\t': *usage = USAGE_TAB; return true;
        default: break;
    }
    for (size_t i = 0; i < sizeof(k_us_punct) / sizeof(k_us_punct[0]); i++) {
        if (c == k_us_punct[i].plain || c == k_us_punct[i].shifted) {
            *usage = k_us_punct[i].usage;
            if (c == k_us_punct[i].shifted) *modifiers = MOD_LEFT_SHIFT;
            return true;
        }
    }
    return false;
}

// Next character of UTF-8 text: its code point (0xFFFD for a malformed sequence) and length in bytes.
static uint32_t utf8_next(const char *s, size_t *len) {
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) {
        *len = 1;
        return u[0];
    }
    size_t n = u[0] >= 0xF0 ? 4 : u[0] >= 0xE0 ? 3 : u[0] >= 0xC0 ? 2 : 0;
    uint32_t cp = n == 4 ? u[0] & 0x07u : n == 3 ? u[0] & 0x0Fu : u[0] & 0x1Fu;
    for (size_t i = 1; i < n; i++) {
        if ((u[i] & 0xC0) != 0x80) n = 0;  // also stops at the terminating NUL
        else cp = (cp << 6) | (u[i] & 0x3Fu);
        if (!n) break;
    }
    *len = n ? n : 1;
    return n ? cp : 0xFFFD;
}

// Typeable characters of `text` (each becomes a press and a release). "\r\n" and a lone "\r" are one Enter.
// Logs one line if characters had to be skipped.
static size_t text_keys(const char *what, const char *text) {
    size_t keys = 0, skipped = 0;
    uint32_t first_skipped = 0;
    for (const char *p = text; *p;) {
        size_t len;
        uint32_t cp = utf8_next(p, &len);
        p += len;
        if (cp == '\r' && *p == '\n') continue;
        uint8_t usage, mods;
        if (cp < 0x80 && hid_us_key(cp == '\r' ? '\n' : (char)cp, &usage, &mods)) {
            keys++;
        } else {
            if (!skipped) first_skipped = cp;
            skipped++;
        }
    }
    if (skipped)
        deck_log("hid: %s: text: %u character(s) cannot be typed with a US layout and are skipped (first U+%04lX)",
                 what, (unsigned)skipped, (unsigned long)first_skipped);
    return keys;
}

// ---- Validation -------------------------------------------------------------------------------------------------

// Checks a hotkey from a layout and returns its modifier byte and keys, or false (logged).
static bool parse_hotkey(const char *what, const deckpult_v0_Hotkey *h, uint8_t *mods, uint8_t keys[6]) {
    memset(keys, 0, 6);
    *mods = 0;
    if (h->keycodes_count > 6) {
        deck_log("hid: %s: invalid hotkey: %u keys, at most 6", what, (unsigned)h->keycodes_count);
        return false;
    }
    if (h->modifiers & ~(uint32_t)PROTO_MODIFIERS) {
        deck_log("hid: %s: invalid hotkey: unknown modifier bits 0x%lX", what,
                 (unsigned long)(h->modifiers & ~(uint32_t)PROTO_MODIFIERS));
        return false;
    }
    *mods = (uint8_t)h->modifiers;
    size_t n = 0;
    for (pb_size_t i = 0; i < h->keycodes_count; i++) {
        uint32_t k = h->keycodes[i];
        if (k == 0) continue;  // "no key"
        if (k >= USAGE_FIRST_MODIFIER && k <= USAGE_LAST_MODIFIER) {
            *mods |= (uint8_t)(1u << (k - USAGE_FIRST_MODIFIER));
        } else if (k >= USAGE_FIRST_KEY && k <= USAGE_LAST_KEY) {
            if (!memchr(keys, (int)k, n)) keys[n++] = (uint8_t)k;
        } else {
            deck_log("hid: %s: invalid hotkey: usage 0x%lX is not a keyboard key", what, (unsigned long)k);
            return false;
        }
    }
    if (*mods == 0 && n == 0) {
        deck_log("hid: %s: invalid hotkey: no keys", what);
        return false;
    }
    return true;
}

// Consumer page 0x0C (HID Usage Tables 1.5, section 15) usage of a media key, 0 if unknown.
static uint16_t media_usage(deckpult_v0_MediaKey key) {
    switch (key) {
        case deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE: return 0xCD;
        case deckpult_v0_MediaKey_MEDIA_KEY_NEXT: return 0xB5;  // Scan Next Track
        case deckpult_v0_MediaKey_MEDIA_KEY_PREV: return 0xB6;  // Scan Previous Track
        case deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_UP: return 0xE9;
        case deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_DOWN: return 0xEA;
        case deckpult_v0_MediaKey_MEDIA_KEY_MUTE: return 0xE2;
        default: return 0;
    }
}

// Steps one action needs, or -1 if it is invalid (logged).
static long action_steps(const char *what, const deckpult_v0_HidAction *a) {
    uint8_t mods, keys[6];
    switch (a->which_kind) {
        case deckpult_v0_HidAction_hotkey_tag:
            if (!parse_hotkey(what, &a->kind.hotkey, &mods, keys)) return -1;
            return mods && keys[0] ? 4 : 2;
        case deckpult_v0_HidAction_text_tag: return a->kind.text ? 2 * (long)text_keys(what, a->kind.text) : 0;
        case deckpult_v0_HidAction_media_tag:
            if (media_usage(a->kind.media)) return 2;
            deck_log("hid: %s: invalid media key %d", what, (int)a->kind.media);
            return -1;
        default: deck_log("hid: %s: invalid action (no kind)", what); return -1;
    }
}

// ---- Queue --------------------------------------------------------------------------------------------------------

static void push(hid_engine_t *e, const hid_step_t *s) {
    e->steps[(e->head + e->count) % HID_QUEUE_STEPS] = *s;
    e->count++;
}

static void push_keys(hid_engine_t *e, uint8_t mods, const uint8_t keys[6]) {
    hid_step_t s = {.type = STEP_KEYS, .modifiers = mods};
    if (keys) memcpy(s.u.keys, keys, 6);
    push(e, &s);
}

static void push_consumer(hid_engine_t *e, uint16_t usage) {
    hid_step_t s = {.type = STEP_CONSUMER};
    s.u.usage = usage;
    push(e, &s);
}

static void enqueue(hid_engine_t *e, const deckpult_v0_HidAction *a) {
    uint8_t mods, keys[6];
    switch (a->which_kind) {
        case deckpult_v0_HidAction_hotkey_tag:
            parse_hotkey("", &a->kind.hotkey, &mods, keys);  // already checked
            // Modifiers go down first and up last, so the computer never sees the key without them.
            if (mods && keys[0]) push_keys(e, mods, NULL);
            push_keys(e, mods, keys);
            if (mods && keys[0]) push_keys(e, mods, NULL);
            push_keys(e, 0, NULL);
            break;
        case deckpult_v0_HidAction_text_tag:
            for (const char *p = a->kind.text; p && *p;) {
                size_t len;
                uint32_t cp = utf8_next(p, &len);
                p += len;
                if (cp == '\r' && *p == '\n') continue;
                uint8_t key[6] = {0};
                if (cp < 0x80 && hid_us_key(cp == '\r' ? '\n' : (char)cp, &key[0], &mods)) {
                    push_keys(e, mods, key);
                    push_keys(e, 0, NULL);
                }
            }
            break;
        case deckpult_v0_HidAction_media_tag:
            push_consumer(e, media_usage(a->kind.media));
            push_consumer(e, 0);
            break;
        default: break;
    }
}

static void drop_queue(hid_engine_t *e) {
    e->head = e->count = 0;
    e->waiting = e->stalled = false;
}

// Whatever `link` holds must be released there.
static void owe_release(hid_engine_t *e, hid_link_t link) {
    if (e->kb_down[link]) e->owe_kb_up[link] = true;
    if (e->cc_down[link]) e->owe_cc_up[link] = true;
}

// ---- Public -------------------------------------------------------------------------------------------------------

const char *hid_link_name(hid_link_t link) {
    switch (link) {
        case HID_LINK_USB: return "USB";
        case HID_LINK_BLE: return "BLE";
        case HID_LINK_BLE_2: return "BLE2";
        case HID_LINK_BLE_3: return "BLE3";
        default: return "none";
    }
}

void hid_engine_init(hid_engine_t *e, const hid_sink_t *sink) {
    memset(e, 0, sizeof(*e));
    e->sink = *sink;
}

hid_run_result_t hid_engine_run(hid_engine_t *e, const char *what, const deckpult_v0_HidAction *actions,
                                pb_size_t count, const uint32_t *delays_ms, pb_size_t delays_count) {
    // Check everything first: a press is queued whole or not at all.
    size_t need = 0;
    for (pb_size_t i = 0; i < count; i++) {
        long n = action_steps(what, &actions[i]);
        if (n < 0) {
            deck_log("hid: %s: press ignored (action %u of %u is invalid)", what, (unsigned)i + 1, (unsigned)count);
            return HID_RUN_INVALID;
        }
        need += (size_t)n;
        if (i < delays_count && delays_ms[i]) need++;
    }
    if (need == 0) return HID_RUN_EMPTY;
    if (e->link == HID_LINK_NONE) return HID_RUN_NO_LINK;
    if (need > (size_t)(HID_QUEUE_STEPS - e->count)) {
        deck_log("hid: %s: queue full (%u steps needed, %u free); press dropped", what, (unsigned)need,
                 (unsigned)(HID_QUEUE_STEPS - e->count));
        return HID_RUN_QUEUE_FULL;
    }
    for (pb_size_t i = 0; i < count; i++) {
        enqueue(e, &actions[i]);
        if (i < delays_count && delays_ms[i]) {
            uint32_t ms = delays_ms[i];
            if (ms > HID_MAX_DELAY_MS) {
                deck_log("hid: %s: delay %lu ms after action %u clamped to %u ms", what, (unsigned long)ms,
                         (unsigned)i + 1, HID_MAX_DELAY_MS);
                ms = HID_MAX_DELAY_MS;
            }
            hid_step_t s = {.type = STEP_WAIT};
            s.u.wait_ms = (uint16_t)ms;
            push(e, &s);
        }
    }
    return HID_RUN_QUEUED;
}

_Static_assert(HID_LINK_COUNT == HID_LINK_BLE + HID_BLE_LINKS, "one hid_link_t per Bluetooth slot");

static void choose_link(hid_engine_t *e) {
    hid_link_t link = HID_LINK_NONE;
    for (int l = HID_LINK_USB; l < HID_LINK_COUNT; l++) {
        if (!e->ready[l] || e->barred[l]) continue;
        // USB, else the Bluetooth link in use, else the lowest slot.
        if (link == HID_LINK_NONE || (link != HID_LINK_USB && l == (int)e->link)) link = (hid_link_t)l;
    }
    if (link == e->link) return;
    if (e->count) {
        deck_log("hid: link %s -> %s; %u queued step(s) dropped", hid_link_name(e->link), hid_link_name(link),
                 (unsigned)e->count);
    }
    drop_queue(e);
    if (e->link != HID_LINK_NONE) owe_release(e, e->link);
    e->link = link;
}

void hid_engine_set_links(hid_engine_t *e, bool usb_ready, uint32_t ble_ready) {
    for (int l = HID_LINK_USB; l < HID_LINK_COUNT; l++) {
        bool ready = l == HID_LINK_USB ? usb_ready : (ble_ready >> (l - HID_LINK_BLE)) & 1;
        if (e->ready[l] && !ready) owe_release(e, (hid_link_t)l);  // sent once the link is back
        e->ready[l] = ready;
    }
    choose_link(e);
}

void hid_engine_allow(hid_engine_t *e, bool usb, uint32_t ble) {
    for (int l = HID_LINK_USB; l < HID_LINK_COUNT; l++)
        e->barred[l] = !(l == HID_LINK_USB ? usb : (ble >> (l - HID_LINK_BLE)) & 1);
    choose_link(e);
}

void hid_engine_cancel(hid_engine_t *e) {
    drop_queue(e);
    for (int l = HID_LINK_USB; l < HID_LINK_COUNT; l++) owe_release(e, (hid_link_t)l);
}

static bool send(hid_engine_t *e, hid_link_t link, const hid_report_t *r) {
    if (!e->sink.send(e->sink.ctx, link, r)) return false;
    if (link == e->link) e->stalled = false;
    bool held = r->modifiers || r->keys[0] || r->usage;
    if (r->kind == HID_REPORT_KEYBOARD) e->kb_down[link] = held;
    else e->cc_down[link] = held;
    return true;
}

// Sends the all-up reports owed to `link`. True when nothing is owed any more.
static bool pay_releases(hid_engine_t *e, hid_link_t link) {
    const hid_report_t kb_up = {.kind = HID_REPORT_KEYBOARD}, cc_up = {.kind = HID_REPORT_CONSUMER};
    if (e->owe_kb_up[link] && send(e, link, &kb_up)) e->owe_kb_up[link] = false;
    if (e->owe_cc_up[link] && send(e, link, &cc_up)) e->owe_cc_up[link] = false;
    return !e->owe_kb_up[link] && !e->owe_cc_up[link];
}

// The chosen link refused a report. After HID_STALL_MS the queue is dropped (what is held stays owed).
static void refused(hid_engine_t *e, uint32_t now_ms) {
    if (!e->stalled) {
        e->stalled = true;
        e->stalled_since = now_ms;
    } else if (now_ms - e->stalled_since >= HID_STALL_MS) {
        if (e->count) {
            deck_log("hid: %s took no report for %u ms; %u queued step(s) dropped", hid_link_name(e->link),
                     HID_STALL_MS, (unsigned)e->count);
        }
        drop_queue(e);
        owe_release(e, e->link);
    }
}

void hid_engine_poll(hid_engine_t *e, uint32_t now_ms) {
    for (int l = HID_LINK_USB; l < HID_LINK_COUNT; l++) {
        if (e->ready[l] && l != (int)e->link) pay_releases(e, (hid_link_t)l);
    }
    if (e->link == HID_LINK_NONE) return;
    if (!pay_releases(e, e->link)) {
        refused(e, now_ms);
        return;
    }
    while (e->count) {
        const hid_step_t *s = &e->steps[e->head];
        if (s->type == STEP_WAIT) {
            if (!e->waiting) {
                e->waiting = true;
                e->wait_until = now_ms + s->u.wait_ms;
            }
            if ((int32_t)(now_ms - e->wait_until) < 0) return;
            e->waiting = false;
        } else {
            hid_report_t r = {.kind = s->type == STEP_KEYS ? HID_REPORT_KEYBOARD : HID_REPORT_CONSUMER};
            if (s->type == STEP_KEYS) {
                r.modifiers = s->modifiers;
                memcpy(r.keys, s->u.keys, 6);
            } else {
                r.usage = s->u.usage;
            }
            if (!send(e, e->link, &r)) {
                refused(e, now_ms);
                return;
            }
        }
        e->head = (uint16_t)((e->head + 1) % HID_QUEUE_STEPS);
        e->count--;
    }
}

hid_link_t hid_engine_link(const hid_engine_t *e) { return e->link; }

bool hid_engine_idle(const hid_engine_t *e) {
    for (int l = 0; l < HID_LINK_COUNT; l++)
        if (e->owe_kb_up[l] || e->owe_cc_up[l]) return false;
    return e->count == 0;
}
