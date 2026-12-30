// BLE HID (HID over GATT) on every board: keyboard + consumer control, battery service, device information, GAP
// appearance "keyboard". Uses the NimBLE host that ships precompiled in the Arduino core 3.3.13 (ESP-IDF 5.5), through
// its C API (see firmware/README.md, "Bluetooth (all boards)", for why not the core's BLE library or NimBLE-Arduino).
//
// Security (D-035):
// - LE Secure Connections only, MITM protection, bonding; the deck has a display and no keyboard, so the method is
//   passkey entry: the deck shows a random 6-digit code, the computer's user types it. The code is never logged.
// - Every HID characteristic and descriptor needs an encrypted, authenticated link. A link that ends up encrypted
//   without MITM protection (Just Works) is dropped and its bond removed.
// - Bonds persist in NVS (CONFIG_BT_NIMBLE_NVS_PERSIST), at most CONFIG_BT_NIMBLE_MAX_BONDS = 3 (D-022). A fourth
//   computer that pairs replaces the oldest bond of a computer that is not connected (store_status).
// - Pairing is open only while the deck has no bond, or during the first PAIRING_WINDOW_MS after power-on; then the
//   deck advertises without the discoverable flag (bonded computers reconnect, new ones do not see it) and drops any
//   connection that tries to pair or does not authenticate within AUTH_TIMEOUT_MS. So a stranger cannot pop up a
//   code over a deck in use or replace a bond.
// - Up to LINK_BLE_COUNT computers at once (D-074), each in a slot of its own. The deck advertises while a slot is free
//   and somebody may come: pairing is open, or a bonded computer is away. Never while a connection still has to
//   authenticate: a stranger holds at most one slot, and there is at most one code on the screen.
// - A slot's reports, LED state and data are its computer's alone: no computer can read what was typed on another.
//
// Threading: GAP and GATT callbacks run on the NimBLE host task. They only touch the atomics below and post
// link_event_t (links.cpp); the loop task sends reports (ble_hid_send) and runs the timeouts (ble_hid_poll).
// Exception: NimBLE reports BLE_GAP_EVENT_NOTIFY_TX from inside ble_gatts_notify_custom(), so on the loop task.
//
// Data link (docs/LINK.md "Bluetooth", D-027): DeckPult's own GATT service on the same connection, with the same
// security. RX writes and the TX CCCD need an encrypted, authenticated link (NimBLE checks the ATT permissions; with
// sm_sc_only that also means a 16-byte key). The bytes are link/link_ble.c: the host task feeds RX pieces to the frame
// decoder (memory from the shared receive budget, device_link.h) and opens / closes the transport; the loop task polls
// it and sends TX pieces (ble_link_*).
#include <esp32-hal-alloc-ble-mem.h>  // tells the Arduino core not to release the BLE controller's memory
#include <esp32-hal.h>                // millis()
#include <esp_random.h>
#include <esp_timer.h>
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <host/ble_store.h>
#include <host/util/util.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "deck/deck_alloc.h"
#include "deckpult_board.h"
#include "device_link.h"
#include "hid/hid_descriptor.h"
#include "link/link_ble.h"
#include "link/link_session.h"
#include "links.h"
#include "log.h"

#if !DECKPULT_BLE
#error "ble_hid.c is only for boards with capabilities.ble (scripts/board_profile.py)"
#endif

void ble_store_config_init(void);  // NimBLE's NVS bond store (ESP-IDF declares it in no header)

#define PAIRING_WINDOW_MS (2 * 60 * 1000)
#define ADV_RETRY_MS 5000              // not connected and not advertising for this long: start again
#define AUTH_TIMEOUT_MS 10000          // pairing closed: a bonded computer encrypts at once
#define PAIRING_AUTH_TIMEOUT_MS 60000  // pairing open: time to type the code
#define MAX_NOTIFY_IN_FLIGHT 2
#define APPEARANCE_KEYBOARD 0x03C1  // Bluetooth Assigned Numbers 2.6.3: category HID (0x00F), subcategory keyboard
#define NO_CONN 0xFFFF

// Data link TX: whole frames waiting for the stack; a KeyEvent frame is ~50 bytes, the largest 521.
#if DECKPULT_PSRAM
#define DATA_TX_RING 4096
#else
#define DATA_TX_RING 2048
#endif
#define DATA_PIECES_PER_PUMP 4
// Data pieces are sent only while at least this many of NimBLE's mbufs (msys: 12 + 24 in the core's build) are free,
// so a HID report always finds a buffer. Deck -> host data is small (Pong, KeyEvent, WifiStatus, Error), so it rarely
// queues ahead of a report at all.
#define DATA_MSYS_FREE_MIN 12

// Device Information PnP ID (Bluetooth DIS 1.1): vendor ID source 2 = USB-IF. Same VID / PID as the S3 boards'
// USB device (Arduino core defaults, firmware/README.md "USB (7B, ES3C35P)").
#define PNP_VID 0x303A
#define PNP_PID 0x1001
#define PNP_VERSION 0x0100

// ---- State shared between the NimBLE host task and the loop task ----------------------------------------------------

_Static_assert(CONFIG_BT_NIMBLE_MAX_CONNECTIONS >= LINK_BLE_COUNT, "NimBLE holds a connection per slot");

typedef struct {
    atomic_uint_fast16_t conn;  // NO_CONN = free
    atomic_bool authenticated;
    atomic_bool kb_subscribed, cc_subscribed;
    atomic_int in_flight;
    atomic_uint_fast32_t connected_at;
    atomic_bool code_shown;  // a passkey is on screen for this connection
    uint8_t kb_value[HID_KEYBOARD_INPUT_LEN], cc_value[HID_CONSUMER_INPUT_LEN], leds;
    link_ble_t data;
    atomic_bool data_enabled;  // ble_link_start() ran (not in the hardware test envs)
} slot_t;

static slot_t s_slots[LINK_BLE_COUNT];
static atomic_bool s_adv_discoverable;  // advertising with the discoverable flag
static uint8_t s_own_addr_type;
static const char *s_name;

static uint16_t s_kb_in_handle, s_cc_in_handle, s_data_tx_handle;
static struct ble_npl_event s_forget_event;  // forget_data_subscriptions() on the host task

static slot_t *slot_of(uint16_t conn) {
    for (int i = 0; i < LINK_BLE_COUNT; i++)
        if (conn != NO_CONN && s_slots[i].conn == conn) return &s_slots[i];
    return NULL;
}

static uint32_t index_of(const slot_t *s) { return (uint32_t)(s - s_slots); }

static int bonds(void) {
    int n = 0;
    return ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &n) == 0 ? n : 0;
}

// 64-bit time: millis() wraps after 49.7 days, which would open the window again.
static bool pairing_open(void) { return bonds() == 0 || esp_timer_get_time() < PAIRING_WINDOW_MS * 1000LL; }

// ---- GATT ---------------------------------------------------------------------------------------------------------

enum {
    ATTR_HID_INFO,
    ATTR_REPORT_MAP,
    ATTR_CONTROL_POINT,
    ATTR_KB_IN,
    ATTR_KB_IN_REF,
    ATTR_KB_OUT,
    ATTR_KB_OUT_REF,
    ATTR_CC_IN,
    ATTR_CC_IN_REF,
    ATTR_BATTERY,
    ATTR_MANUFACTURER,
    ATTR_PNP_ID,
    ATTR_DATA_RX,
    ATTR_DATA_TX,
};

static const uint8_t k_report_map[] = {HID_DESCRIPTOR_BYTES};
static const uint8_t k_hid_info[] = {0x11, 0x01, 0x00, 0x02};  // bcdHID 1.11, country 0, flags: normally connectable
static const uint8_t k_kb_in_ref[] = {DECK_HID_ID_KEYBOARD, 1};   // Report Reference: ID, type 1 = input
static const uint8_t k_kb_out_ref[] = {DECK_HID_ID_KEYBOARD, 2};  // type 2 = output
static const uint8_t k_cc_in_ref[] = {DECK_HID_ID_CONSUMER, 1};
static const uint8_t k_battery = 100;  // USB-powered (D-016); HOGP asks for a battery service
static const uint8_t k_pnp_id[] = {0x02, PNP_VID & 0xFF, PNP_VID >> 8, PNP_PID & 0xFF, PNP_PID >> 8,
                                   PNP_VERSION & 0xFF, PNP_VERSION >> 8};

static int read_bytes(struct ble_gatt_access_ctxt *ctxt, const void *data, size_t len) {
    return os_mbuf_append(ctxt->om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

// Host task. The pieces go to the frame decoder in small copies (an ATT write may arrive as an mbuf chain).
static int data_rx(uint16_t conn, struct ble_gatt_access_ctxt *ctxt) {
    slot_t *s = slot_of(conn);
    if (!s || !s->authenticated) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;  // NimBLE checked it too
    uint8_t chunk[128];
    uint16_t total = OS_MBUF_PKTLEN(ctxt->om);
    for (uint16_t off = 0; off < total;) {
        uint16_t n = total - off < sizeof(chunk) ? total - off : sizeof(chunk);
        if (os_mbuf_copydata(ctxt->om, off, n, chunk) != 0) return BLE_ATT_ERR_UNLIKELY;
        link_ble_rx(&s->data, chunk, n);
        off += n;
    }
    return 0;
}

static int access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)attr;
    bool write = ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR || ctxt->op == BLE_GATT_ACCESS_OP_WRITE_DSC;
    slot_t *s = slot_of(conn);
    if (!s) return BLE_ATT_ERR_UNLIKELY;
    switch ((int)(intptr_t)arg) {
        case ATTR_HID_INFO: return read_bytes(ctxt, k_hid_info, sizeof(k_hid_info));
        case ATTR_REPORT_MAP: return read_bytes(ctxt, k_report_map, sizeof(k_report_map));
        case ATTR_CONTROL_POINT: return 0;  // suspend / exit suspend: nothing to do
        case ATTR_KB_IN: return read_bytes(ctxt, s->kb_value, sizeof(s->kb_value));
        case ATTR_KB_IN_REF: return read_bytes(ctxt, k_kb_in_ref, sizeof(k_kb_in_ref));
        case ATTR_KB_OUT:
            if (!write) return read_bytes(ctxt, &s->leds, 1);
            if (OS_MBUF_PKTLEN(ctxt->om) != HID_KEYBOARD_OUTPUT_LEN) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
            return os_mbuf_copydata(ctxt->om, 0, 1, &s->leds) == 0 ? 0 : BLE_ATT_ERR_UNLIKELY;
        case ATTR_KB_OUT_REF: return read_bytes(ctxt, k_kb_out_ref, sizeof(k_kb_out_ref));
        case ATTR_CC_IN: return read_bytes(ctxt, s->cc_value, sizeof(s->cc_value));
        case ATTR_CC_IN_REF: return read_bytes(ctxt, k_cc_in_ref, sizeof(k_cc_in_ref));
        case ATTR_BATTERY: return read_bytes(ctxt, &k_battery, 1);
        case ATTR_MANUFACTURER: return read_bytes(ctxt, s_name, strlen(s_name));
        case ATTR_PNP_ID: return read_bytes(ctxt, k_pnp_id, sizeof(k_pnp_id));
        case ATTR_DATA_RX: return write ? data_rx(conn, ctxt) : BLE_ATT_ERR_READ_NOT_PERMITTED;
        default: return BLE_ATT_ERR_UNLIKELY;  // also ATTR_DATA_TX: notify only, no reads
    }
}

#define ARG(a) ((void *)(intptr_t)(a))
// HID data needs an encrypted link with MITM protection (LE Secure Connections passkey).
#define SECURE_READ (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#define SECURE_WRITE (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define SECURE_WRITE_NO_RSP (BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define SECURE_DSC_READ (BLE_ATT_F_READ | BLE_ATT_F_READ_ENC | BLE_ATT_F_READ_AUTHEN)
// The CCCD NimBLE adds for a notify characteristic is writable by anyone unless these are set (ble_gatts.c,
// ble_gatts_chr_clt_cfg_flags_from_chr_flags in the core's esp-nimble). The HID reports' CCCDs stay as they were.
#define SECURE_NOTIFY (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_AUTHEN)

// docs/LINK.md "Bluetooth": 321d000x-f23a-4a49-81aa-393886b936f1, bytes in NimBLE's order (little-endian).
#define DATA_UUID(x) \
    BLE_UUID128_DECLARE(0xf1, 0x36, 0xb9, 0x86, 0x38, 0x39, 0xaa, 0x81, 0x49, 0x4a, 0x3a, 0xf2, (x), 0x00, 0x1d, 0x32)

static const struct ble_gatt_svc_def k_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x1812),  // Human Interface Device
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = BLE_UUID16_DECLARE(0x2A4A), .access_cb = access, .arg = ARG(ATTR_HID_INFO),
                 .flags = SECURE_READ},
                {.uuid = BLE_UUID16_DECLARE(0x2A4B), .access_cb = access, .arg = ARG(ATTR_REPORT_MAP),
                 .flags = SECURE_READ},
                {.uuid = BLE_UUID16_DECLARE(0x2A4C), .access_cb = access, .arg = ARG(ATTR_CONTROL_POINT),
                 .flags = SECURE_WRITE_NO_RSP},
                {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = access, .arg = ARG(ATTR_KB_IN),
                 .flags = SECURE_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_kb_in_handle,
                 .descriptors =
                     (struct ble_gatt_dsc_def[]){
                         {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = SECURE_DSC_READ, .access_cb = access,
                          .arg = ARG(ATTR_KB_IN_REF)},
                         {0}}},
                {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = access, .arg = ARG(ATTR_KB_OUT),
                 .flags = SECURE_READ | SECURE_WRITE | SECURE_WRITE_NO_RSP,
                 .descriptors =
                     (struct ble_gatt_dsc_def[]){
                         {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = SECURE_DSC_READ, .access_cb = access,
                          .arg = ARG(ATTR_KB_OUT_REF)},
                         {0}}},
                {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = access, .arg = ARG(ATTR_CC_IN),
                 .flags = SECURE_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_cc_in_handle,
                 .descriptors =
                     (struct ble_gatt_dsc_def[]){
                         {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = SECURE_DSC_READ, .access_cb = access,
                          .arg = ARG(ATTR_CC_IN_REF)},
                         {0}}},
                {0}},
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180F),  // Battery
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = BLE_UUID16_DECLARE(0x2A19), .access_cb = access, .arg = ARG(ATTR_BATTERY),
                 .flags = BLE_GATT_CHR_F_READ},
                {0}},
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180A),  // Device Information
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = BLE_UUID16_DECLARE(0x2A29), .access_cb = access, .arg = ARG(ATTR_MANUFACTURER),
                 .flags = BLE_GATT_CHR_F_READ},
                {.uuid = BLE_UUID16_DECLARE(0x2A50), .access_cb = access, .arg = ARG(ATTR_PNP_ID),
                 .flags = BLE_GATT_CHR_F_READ},
                {0}},
    },
    {
        // DeckPult data link; not advertised (the system connects the deck as a keyboard, the app finds the service).
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = DATA_UUID(0x01),
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = DATA_UUID(0x02), .access_cb = access, .arg = ARG(ATTR_DATA_RX),
                 .flags = SECURE_WRITE | SECURE_WRITE_NO_RSP},
                {.uuid = DATA_UUID(0x03), .access_cb = access, .arg = ARG(ATTR_DATA_TX), .flags = SECURE_NOTIFY,
                 .val_handle = &s_data_tx_handle},
                {0}},
    },
    {0},
};

// ---- GAP ----------------------------------------------------------------------------------------------------------

static int gap_event(struct ble_gap_event *event, void *arg);

// See "Up to LINK_BLE_COUNT computers" above.
static bool advertising_wanted(void) {
    int used = 0;
    for (int i = 0; i < LINK_BLE_COUNT; i++) {
        if (s_slots[i].conn == NO_CONN) continue;
        if (!s_slots[i].authenticated) return false;
        used++;
    }
    return used < LINK_BLE_COUNT && (pairing_open() || used < bonds());
}

static void advertise(void) {
    if (!advertising_wanted() || ble_gap_adv_active()) return;
    bool open = pairing_open();
    struct ble_hs_adv_fields fields = {0};
    // Without the discoverable flag computers do not list the deck, but bonded ones still reconnect.
    fields.flags = (open ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = APPEARANCE_KEYBOARD;
    fields.appearance_is_present = 1;
    fields.uuids16 = (ble_uuid16_t[]){BLE_UUID16_INIT(0x1812)};
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    fields.name = (const uint8_t *)s_name;
    fields.name_len = (uint8_t)strlen(s_name);
    fields.name_is_complete = 1;
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = open ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON};
    if (ble_gap_adv_set_fields(&fields) != 0 ||
        ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL) != 0) {
        link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_ADVERTISING_FAILED);
        return;
    }
    s_adv_discoverable = open;
    link_event_post(LINK_EVENT_BLE_NOTE, open ? BLE_NOTE_ADVERTISING_OPEN : BLE_NOTE_ADVERTISING_BONDED);
}

// Random 6-digit code from the hardware RNG (uniform: values above the largest multiple of 10^6 are drawn again).
static uint32_t random_passkey(void) {
    const uint32_t limit = UINT32_MAX - UINT32_MAX % 1000000u;
    uint32_t r;
    do r = esp_random();
    while (r >= limit);
    return r % 1000000u;
}

// The host app subscribes again on every connection (docs/LINK.md). NimBLE keeps a bonded peer's subscriptions in NVS,
// at most CONFIG_BT_NIMBLE_MAX_CCCDS = 8 for all bonds: three computers with both HID reports are 6 of them. So the TX
// subscriptions are not kept: this runs after NimBLE has stored one, and for a bond of an older firmware.
static void forget_data_subscriptions(struct ble_npl_event *event) {
    (void)event;
    struct ble_store_key_cccd key = {.peer_addr = *BLE_ADDR_ANY, .chr_val_handle = s_data_tx_handle};
    for (int i = 0; i < CONFIG_BT_NIMBLE_MAX_CCCDS && ble_store_delete_cccd(&key) == 0; i++) {}
}

static void connection_gone(slot_t *s) {
    link_ble_close(&s->data);  // before the next connection can open it again
    s->conn = NO_CONN;
    s->authenticated = false;
    s->kb_subscribed = s->cc_subscribed = false;
    s->in_flight = 0;
    if (atomic_exchange(&s->code_shown, false)) link_event_post(LINK_EVENT_PAIRING_ENDED, 0);
    link_event_post(LINK_EVENT_BLE_DISCONNECTED, index_of(s));
}

static void connected(uint16_t conn) {
    slot_t *s = NULL;
    for (int i = 0; i < LINK_BLE_COUNT && !s; i++)
        if (s_slots[i].conn == NO_CONN) s = &s_slots[i];
    if (!s) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }
    s->authenticated = false;
    s->in_flight = 0;
    s->leds = 0;
    memset(s->kb_value, 0, sizeof(s->kb_value));  // the last computer's
    memset(s->cc_value, 0, sizeof(s->cc_value));
    s->connected_at = millis();
    s->conn = conn;
    ble_gap_security_initiate(conn);  // bonded computers encrypt, others must pair
}

static void encryption_changed(uint16_t conn, int status) {
    struct ble_gap_conn_desc desc;
    slot_t *s = slot_of(conn);
    if (!s) return;  // refused in connected()
    if (status != 0 || ble_gap_conn_find(conn, &desc) != 0) {
        ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);  // pairing failed or timed out; DISCONNECT ends the code screen
        return;
    }
    if (!desc.sec_state.encrypted || !desc.sec_state.authenticated || desc.sec_state.key_size < 16) {
        // Never Just Works: whatever bond this produced is removed.
        link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_NOT_AUTHENTICATED);
        ble_store_util_delete_peer(&desc.peer_id_addr);
        ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);
        return;
    }
    if (s->authenticated) return;  // the key was refreshed
    s->authenticated = true;
    if (atomic_exchange(&s->code_shown, false)) link_event_post(LINK_EVENT_PAIRING_ENDED, 1);
    link_event_post(LINK_EVENT_BLE_CONNECTED, index_of(s));
    advertise();  // for the next computer
}

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) connected(event->connect.conn_handle);
            else advertise();
            break;
        case BLE_GAP_EVENT_DISCONNECT: {
            slot_t *s = slot_of(event->disconnect.conn.conn_handle);
            if (s) connection_gone(s);
            advertise();
            break;
        }
        case BLE_GAP_EVENT_ADV_COMPLETE: advertise(); break;
        case BLE_GAP_EVENT_ENC_CHANGE: encryption_changed(event->enc_change.conn_handle, event->enc_change.status); break;
        case BLE_GAP_EVENT_PASSKEY_ACTION: {
            uint16_t conn = event->passkey.conn_handle;
            slot_t *s = slot_of(conn);
            if (!s || event->passkey.params.action != BLE_SM_IOACT_DISP || !pairing_open()) {
                link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_PAIRING_REFUSED);
                ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
                break;
            }
            struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = random_passkey()};
            if (ble_sm_inject_io(conn, &io) != 0) {
                ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);
                break;
            }
            s->code_shown = true;
            s->connected_at = millis();  // the pairing timeout counts from the code
            link_event_post(LINK_EVENT_PAIRING_CODE, io.passkey);
            break;
        }
        case BLE_GAP_EVENT_REPEAT_PAIRING: {
            // The computer lost its bond and wants a new one. Only while pairing is open: otherwise a stranger using
            // a bonded computer's address could delete that bond.
            if (!pairing_open()) {
                link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_REPAIR_REFUSED);
                return BLE_GAP_REPEAT_PAIRING_IGNORE;
            }
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0)
                ble_store_util_delete_peer(&desc.peer_id_addr);
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        case BLE_GAP_EVENT_SUBSCRIBE: {
            slot_t *s = slot_of(event->subscribe.conn_handle);
            if (!s) break;
            if (event->subscribe.attr_handle == s_kb_in_handle) s->kb_subscribed = event->subscribe.cur_notify;
            if (event->subscribe.attr_handle == s_cc_in_handle) s->cc_subscribed = event->subscribe.cur_notify;
            if (event->subscribe.attr_handle == s_data_tx_handle) {
                // NimBLE refuses the CCCD write without authentication; a subscription restored from the bond store
                // arrives after ENC_CHANGE. Checked again anyway: never open the transport on an unauthenticated link.
                if (event->subscribe.cur_notify && s->authenticated && s->data_enabled) link_ble_open(&s->data);
                else link_ble_close(&s->data);
                ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_forget_event);  // NimBLE stores it after this
            }
            break;
        }
        case BLE_GAP_EVENT_NOTIFY_TX: {
            // Only HID reports count against MAX_NOTIFY_IN_FLIGHT; data pieces have their own limit (ble_link_pump).
            if (event->notify_tx.attr_handle != s_kb_in_handle && event->notify_tx.attr_handle != s_cc_in_handle) break;
            slot_t *s = slot_of(event->notify_tx.conn_handle);
            if (s && !event->notify_tx.indication && atomic_fetch_sub(&s->in_flight, 1) <= 0) s->in_flight = 0;
            break;
        }
        default: break;
    }
    return 0;
}

typedef struct {
    struct ble_store_key_cccd key;
    bool found;
} spare_cccd_t;

// The first stored subscription that is not one of the HID reports'.
static int find_spare_cccd(int obj_type, union ble_store_value *val, void *arg) {
    (void)obj_type;
    spare_cccd_t *spare = arg;
    if (val->cccd.chr_val_handle == s_kb_in_handle || val->cccd.chr_val_handle == s_cc_in_handle) return 0;
    ble_store_key_from_value_cccd(&spare->key, &val->cccd);
    spare->found = true;
    return 1;  // stop
}

// The store is full. NimBLE's own answer (ble_store_util_status_rr) unpairs the oldest other computer, whatever did not
// fit and even if it is connected.
static int store_status(struct ble_store_status_event *event, void *arg) {
    if (event->event_code != BLE_STORE_EVENT_OVERFLOW) return ble_store_util_status_rr(event, arg);
    if (event->overflow.obj_type == BLE_STORE_OBJ_TYPE_CCCD) {
        // A subscription: drop a spare one (TX, or Service Changed: this table changes only with the firmware).
        spare_cccd_t spare = {0};
        ble_store_iterate(BLE_STORE_OBJ_TYPE_CCCD, find_spare_cccd, &spare);
        if (spare.found && ble_store_delete_cccd(&spare.key) == 0) {
            link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_SUBSCRIPTION_DROPPED);
            return 0;
        }
        return BLE_HS_ESTORE_CAP;  // never at the price of a bond
    }
    if (event->overflow.obj_type != BLE_STORE_OBJ_TYPE_OUR_SEC && event->overflow.obj_type != BLE_STORE_OBJ_TYPE_PEER_SEC)
        return ble_store_util_status_rr(event, arg);
    link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_BOND_REPLACED);
    // A bond: the oldest one whose computer is away (at least one is, or no slot had been free for the new one).
    ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, CONFIG_BT_NIMBLE_MAX_BONDS) == 0) {
        for (int i = 0; i < n; i++) {
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find_by_addr(&peers[i], &desc) != 0) return ble_gap_unpair(&peers[i]);
        }
    }
    return ble_store_util_status_rr(event, arg);
}

static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    advertise();
}

static void host_task(void *param) {
    (void)param;
    nimble_port_run();  // returns only after nimble_port_stop()
    nimble_port_freertos_deinit();
}

// ---- Public -------------------------------------------------------------------------------------------------------

esp_err_t ble_hid_start(const char *device_name) {
    s_name = device_name;
    for (int i = 0; i < LINK_BLE_COUNT; i++) s_slots[i].conn = NO_CONN;
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        deck_log("ble: NimBLE init failed: %s", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = store_status;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;  // no legacy pairing
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(k_services);
    if (rc == 0) rc = ble_gatts_add_svcs(k_services);
    if (rc == 0) rc = ble_svc_gap_device_name_set(device_name);
    if (rc == 0) rc = ble_svc_gap_device_appearance_set(APPEARANCE_KEYBOARD);
    if (rc != 0) {
        deck_log("ble: GATT setup failed: NimBLE error %d", rc);
        return ESP_FAIL;
    }
    ble_store_config_init();
    ble_npl_event_init(&s_forget_event, forget_data_subscriptions, NULL);
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

bool ble_hid_send(int slot, const hid_report_t *report) {
    slot_t *s = &s_slots[slot];
    uint16_t conn = (uint16_t)s->conn;
    bool keyboard = report->kind == HID_REPORT_KEYBOARD;
    if (conn == NO_CONN || !s->authenticated || !(keyboard ? s->kb_subscribed : s->cc_subscribed)) return false;
    if (s->in_flight >= MAX_NOTIFY_IN_FLIGHT) return false;
    uint8_t bytes[8];
    uint8_t len = hid_report_bytes(report, bytes);
    struct os_mbuf *om = ble_hs_mbuf_from_flat(bytes, len);
    if (!om) return false;
    memcpy(keyboard ? s->kb_value : s->cc_value, bytes, len);  // what a read of the report returns
    s->in_flight++;
    // NimBLE takes the buffer and reports the outcome with BLE_GAP_EVENT_NOTIFY_TX, also on failure.
    return ble_gatts_notify_custom(conn, keyboard ? s_kb_in_handle : s_cc_in_handle, om) == 0;
}

bool ble_hid_connected(int slot) { return s_slots[slot].conn != NO_CONN && s_slots[slot].authenticated; }

void ble_hid_poll(void) {
    static bool silent;  // should advertise and does not
    static uint32_t silent_since;
    if (!ble_hs_synced()) return;
    bool active = ble_gap_adv_active(), wanted = advertising_wanted();
    if (active || !wanted) {
        silent = false;
    } else if (!silent) {
        silent = true;
        silent_since = millis();
    } else if (millis() - silent_since > ADV_RETRY_MS) {
        silent = false;
        advertise();
    }
    if (active && s_adv_discoverable && !pairing_open()) {
        // The pairing window closed: advertise again without the discoverable flag, if a bonded computer is away.
        s_adv_discoverable = false;
        ble_gap_adv_stop();
        advertise();
    }
    for (int i = 0; i < LINK_BLE_COUNT; i++) {
        slot_t *s = &s_slots[i];
        uint16_t conn = (uint16_t)s->conn;
        if (conn == NO_CONN) continue;
        uint32_t limit = s->code_shown || pairing_open() ? PAIRING_AUTH_TIMEOUT_MS : AUTH_TIMEOUT_MS;
        uint32_t since = (uint32_t)s->connected_at;  // read before the clock: the host task may set it in between
        if (!s->authenticated && millis() - since > limit) {
            s->connected_at = millis();  // one terminate per timeout
            link_event_post(LINK_EVENT_BLE_NOTE, BLE_NOTE_AUTH_TIMEOUT);
            ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
}

// ---- Data link (loop task, device_link.h) ----------------------------------------------------------------------------

void ble_link_start(void) {
    for (int i = 0; i < LINK_BLE_COUNT; i++) {
        uint8_t *ring = deck_big_alloc(DATA_TX_RING);  // PSRAM where there is any: only the loop task uses it
        if (!ring) {
            deck_log("ble: no memory for the data link of slot %d", i + 1);
            continue;
        }
        link_ble_init(&s_slots[i].data, &link_rx_alloc, ring, DATA_TX_RING);
        s_slots[i].data_enabled = true;
    }
}

void ble_link_poll(int slot, size_t max, const link_ble_sink_t *sink) {
    if (s_slots[slot].data_enabled) link_ble_poll(&s_slots[slot].data, max, sink);
}

bool ble_link_send(int slot, const uint8_t *envelope, size_t len) {
    return s_slots[slot].data_enabled && link_ble_send(&s_slots[slot].data, envelope, len);
}

bool ble_link_send_owned(int slot, uint8_t *envelope, size_t len) {
    if (s_slots[slot].data_enabled) return link_ble_send_owned(&s_slots[slot].data, envelope, len);
    free(envelope);
    return false;
}

static link_ble_piece_result_t data_piece(void *ctx, const uint8_t *piece, size_t len) {
    uint16_t conn = *(const uint16_t *)ctx;
    if (os_msys_num_free() < DATA_MSYS_FREE_MIN) return LINK_BLE_PIECE_BUSY;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(piece, (uint16_t)len);
    if (!om) return LINK_BLE_PIECE_BUSY;
    // Consumes `om` whatever the outcome; on failure the same piece is sent again from the ring.
    int rc = ble_gatts_notify_custom(conn, s_data_tx_handle, om);
    if (rc == 0) return LINK_BLE_PIECE_SENT;
    if (rc == BLE_HS_ENOTCONN) return LINK_BLE_PIECE_GONE;
    return rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY ? LINK_BLE_PIECE_BUSY : LINK_BLE_PIECE_FAILED;
}

void ble_link_pump(void) {
    for (int i = 0; i < LINK_BLE_COUNT; i++) {
        slot_t *s = &s_slots[i];
        uint16_t conn = (uint16_t)s->conn;
        if (!s->data_enabled || conn == NO_CONN || !s->authenticated || !link_ble_tx_queued(&s->data)) continue;
        uint16_t mtu = ble_att_mtu(conn);  // 0 if the connection just ended
        if (mtu) link_ble_pump(&s->data, mtu, DATA_PIECES_PER_PUMP, data_piece, &conn);
    }
}
