#include "link_session.h"

#include <stdio.h>
#include <string.h>

#include "hw/log.h"
#include "pb_encode.h"

#define COPY(dst, src) snprintf(dst, sizeof(dst), "%s", src)

const char *link_name(link_id_t id) {
    switch (id) {
        case LINK_USB: return "usb";
        case LINK_BLE: return "ble";
        case LINK_WIFI: return "wifi";
        default: return "?";
    }
}

static deckpult_v0_Transport transport_of(link_id_t id) {
    switch (id) {
        case LINK_USB: return deckpult_v0_Transport_TRANSPORT_USB;
        case LINK_BLE: return deckpult_v0_Transport_TRANSPORT_BLE;
        case LINK_WIFI: return deckpult_v0_Transport_TRANSPORT_WIFI;
        default: return deckpult_v0_Transport_TRANSPORT_UNSPECIFIED;
    }
}

void link_device_id(const uint8_t mac[6], char *out, size_t size) {
    snprintf(out, size, "dp-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void link_session_init(link_session_t *s, link_id_t id, const link_device_info_t *info, link_send_fn send, void *ctx) {
    memset(s, 0, sizeof(*s));
    s->id = id;
    s->info = info;
    s->send = send;
    s->send_ctx = ctx;
}

bool link_session_active(const link_session_t *s) {
    return s->state == LINK_SESSION_HELLO_SENT || s->state == LINK_SESSION_READY || s->state == LINK_SESSION_MISMATCH;
}

bool link_session_ready(const link_session_t *s) { return s->state == LINK_SESSION_READY; }

bool link_session_timed_out(const link_session_t *s, uint32_t now_ms) {
    return link_session_active(s) && now_ms - s->last_rx_ms >= LINK_TIMEOUT_MS;
}

bool link_session_send(link_session_t *s, deckpult_v0_Envelope *msg) {
    if (s->state == LINK_SESSION_DOWN || !s->send) return false;
    msg->seq = ++s->tx_seq;
    msg->ack = s->rx_seq;
    uint8_t buf[LINK_MAX_SEND];
    pb_ostream_t os = pb_ostream_from_buffer(buf, sizeof(buf));
    if (!pb_encode(&os, deckpult_v0_Envelope_fields, msg)) {
        deck_log("link %s: cannot encode message %u: %s", link_name(s->id), (unsigned)msg->which_body,
                 PB_GET_ERROR(&os));
        return false;
    }
    return s->send(s->send_ctx, s->id, buf, os.bytes_written);
}

bool link_session_send_error(link_session_t *s, deckpult_v0_ErrorCode code, const char *message, uint32_t in_reply_to) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_error_tag;
    e.body.error.code = code;
    COPY(e.body.error.message, message);
    e.body.error.in_reply_to = in_reply_to;
    return link_session_send(s, &e);
}

static void send_hello(link_session_t *s) {
    const link_device_info_t *d = s->info;
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_hello_tag;
    deckpult_v0_Hello *h = &e.body.hello;
    h->protocol_version = deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT;
    COPY(h->firmware_version, d->firmware_version);
    COPY(h->device_id, d->device_id);
    COPY(h->board_id, d->board_id);
    h->width = d->width;
    h->height = d->height;
    h->shape = d->shape;
    h->has_capabilities = true;
    h->capabilities = d->capabilities;
    h->transport = transport_of(s->id);
    h->host_slot = d->host_slot;
    if (!link_session_send(s, &e)) deck_log("link %s: Hello could not be sent", link_name(s->id));
}

// A new session on this link: counters from the start, Hello, waiting for HelloAck.
static void start(link_session_t *s, uint32_t now_ms) {
    s->tx_seq = 0;
    s->host_protocol = 0;
    s->host_id[0] = s->host_name[0] = 0;
    s->state = LINK_SESSION_HELLO_SENT;
    s->last_rx_ms = now_ms;
    send_hello(s);
}

void link_session_up(link_session_t *s, uint32_t now_ms) {
    s->rx_seq = 0;
    s->logged_listening = false;
    if (s->id == LINK_WIFI) {
        start(s, now_ms);  // the deck opened the connection, so it speaks first
    } else {
        s->state = LINK_SESSION_LISTENING;  // a serial port does not tell whether an app listens: the host opens
        s->tx_seq = 0;
    }
}

void link_session_down(link_session_t *s) {
    s->state = LINK_SESSION_DOWN;
    s->tx_seq = s->rx_seq = 0;
    s->host_id[0] = s->host_name[0] = 0;
}

static bool allowed_before_ack(pb_size_t body) {
    return body == deckpult_v0_Envelope_hello_tag || body == deckpult_v0_Envelope_hello_ack_tag ||
           body == deckpult_v0_Envelope_ping_tag || body == deckpult_v0_Envelope_pong_tag ||
           body == deckpult_v0_Envelope_error_tag;
}

static void pong(link_session_t *s, uint64_t timestamp_ms) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_pong_tag;
    e.body.pong.timestamp_ms = timestamp_ms;
    link_session_send(s, &e);
}

uint32_t link_session_receive(link_session_t *s, const deckpult_v0_Envelope *msg, uint32_t now_ms) {
    uint32_t result = 0;
    if (s->state == LINK_SESSION_DOWN) return LINK_RX_IGNORED;
    // USB: every envelope with seq 1 (re)starts the session; the host sends Ping seq 1 until Hello arrives.
    if (s->id != LINK_WIFI && msg->seq == 1) {
        s->rx_seq = 1;
        deck_log("link %s: session started by the host", link_name(s->id));
        start(s, now_ms);
        result |= LINK_RX_RESTARTED;
        if (msg->which_body == deckpult_v0_Envelope_ping_tag) return result;  // answered with Hello, not Pong
    }
    if (s->state == LINK_SESSION_LISTENING) {
        if (!s->logged_listening) deck_log("link %s: message before the host opened a session; ignored", link_name(s->id));
        s->logged_listening = true;
        return LINK_RX_IGNORED;
    }
    s->rx_seq = msg->seq;
    s->last_rx_ms = now_ms;  // any decodable envelope counts for the 15 s rule (docs/LINK.md rule 3)

    if (s->state != LINK_SESSION_READY && !allowed_before_ack(msg->which_body)) {
        link_session_send_error(s, deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE,
                                s->state == LINK_SESSION_MISMATCH ? "protocol version differs; update the firmware"
                                                                  : "no HelloAck yet",
                                msg->seq);
        return result | LINK_RX_REJECTED;
    }

    switch (msg->which_body) {
        case deckpult_v0_Envelope_hello_ack_tag: {
            const deckpult_v0_HelloAck *a = &msg->body.hello_ack;
            bool was_ready = s->state == LINK_SESSION_READY;
            s->host_protocol = a->protocol_version;
            COPY(s->host_id, a->host_id);
            COPY(s->host_name, a->host_name);
            if (a->protocol_version == deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT) {
                s->state = LINK_SESSION_READY;
                if (!was_ready) {
                    deck_log("link %s: connected to '%s' (app %s)", link_name(s->id), a->host_name, a->app_version);
                }
            } else {
                s->state = LINK_SESSION_MISMATCH;
                deck_log("link %s: '%s' speaks protocol %lu, this firmware %d; only Hello and Ping until an update",
                         link_name(s->id), a->host_name, (unsigned long)a->protocol_version,
                         (int)deckpult_v0_ProtocolVersion_PROTOCOL_VERSION_CURRENT);
            }
            return result | LINK_RX_READY;
        }
        case deckpult_v0_Envelope_ping_tag: pong(s, msg->body.ping.timestamp_ms); return result;
        case deckpult_v0_Envelope_pong_tag: return result;
        case deckpult_v0_Envelope_hello_tag: return result;  // a host has nothing to say with Hello; harmless
        case deckpult_v0_Envelope_error_tag:
            deck_log("link %s: host reports error %d (in reply to %lu): %s", link_name(s->id),
                     (int)msg->body.error.code, (unsigned long)msg->body.error.in_reply_to, msg->body.error.message);
            return result;
        default: return result | LINK_RX_DELIVER;
    }
}
