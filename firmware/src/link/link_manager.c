#include "link_manager.h"

#include <stdio.h>
#include <string.h>

#include "hw/log.h"
#include "link_frame.h"  // LINK_MAX_ENVELOPE
#include "pb_decode.h"

static void changed(link_manager_t *m) {
    if (m->io.changed) m->io.changed(m->io.ctx);
}

void link_manager_init(link_manager_t *m, const link_device_info_t *info, const link_manager_io_t *io) {
    memset(m, 0, sizeof(*m));
    m->info = *info;
    m->io = *io;
    m->upload_link = -1;
    m->wifi_capable = info->capabilities.wifi;
    m->wifi_status.state = deckpult_v0_WifiState_WIFI_STATE_OFF;
    for (int i = 0; i < LINK_COUNT; i++) link_session_init(&m->links[i], (link_id_t)i, &m->info, io->send, io->ctx);
}

int link_manager_best(const link_manager_t *m) {
    for (int i = 0; i < LINK_COUNT; i++)
        if (link_session_ready(&m->links[i])) return i;
    return -1;
}

bool link_manager_ready(const link_manager_t *m, link_id_t link) { return link_session_ready(&m->links[link]); }

const link_session_t *link_manager_session(const link_manager_t *m, link_id_t link) { return &m->links[link]; }

// The link that carried the upload in progress is gone or restarted: the deck discards the staged pages.
static void upload_lost_on(link_manager_t *m, link_id_t link) {
    if (m->upload_link != (int)link) return;
    m->upload_link = -1;
    deck_log("link %s: layout upload interrupted; staged pages discarded", link_name(link));
    if (m->io.deck_link_lost) m->io.deck_link_lost(m->io.ctx);
}

void link_manager_up(link_manager_t *m, link_id_t link, uint32_t now_ms) {
    link_session_t *s = &m->links[link];
    if (s->state != LINK_SESSION_DOWN) {  // up again without down in between: treat as a new connection
        upload_lost_on(m, link);
        link_session_down(s);
    }
    link_session_up(s, now_ms);
    changed(m);
}

void link_manager_down(link_manager_t *m, link_id_t link) {
    link_session_t *s = &m->links[link];
    if (s->state == LINK_SESSION_DOWN) return;
    if (link_session_active(s)) deck_log("link %s: closed", link_name(link));
    link_session_down(s);
    upload_lost_on(m, link);
    changed(m);
}

void link_manager_poll(link_manager_t *m, uint32_t now_ms) {
    for (int i = 0; i < LINK_COUNT; i++) {
        link_session_t *s = &m->links[i];
        if (!link_session_timed_out(s, now_ms)) continue;
        deck_log("link %s: nothing from the host for %d s; link dropped", link_name(s->id), LINK_TIMEOUT_MS / 1000);
        if (s->id == LINK_WIFI) {
            link_session_down(s);
            if (m->io.drop) m->io.drop(m->io.ctx, s->id);
        } else {  // the port stays; the host opens a new session with seq 1
            link_session_down(s);
            link_session_up(s, now_ms);
        }
        upload_lost_on(m, s->id);
        changed(m);
    }
}

static void send_wifi_status(link_session_t *s, const deckpult_v0_WifiStatus *status) {
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_wifi_status_tag;
    e.body.wifi_status = *status;
    link_session_send(s, &e);
}

void link_manager_set_wifi_status(link_manager_t *m, const deckpult_v0_WifiStatus *status) {
    if (memcmp(&m->wifi_status, status, sizeof(*status)) == 0) return;
    m->wifi_status = *status;
    int best = link_manager_best(m);
    if (best >= 0) send_wifi_status(&m->links[best], status);
}

bool link_manager_send_key_event(link_manager_t *m, const deckpult_v0_KeyEvent *event) {
    int best = link_manager_best(m);
    if (best < 0) {
        m->key_events_lost++;
        return false;
    }
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_key_event_tag;
    e.body.key_event = *event;
    if (link_session_send(&m->links[best], &e)) return true;
    m->key_events_lost++;
    deck_log("link %s: key event %s/%s lost (send queue full)", link_name((link_id_t)best), event->page_id,
             event->key_id);
    return false;
}

static void reply_error(link_session_t *s, const deckpult_v0_Error *error, uint32_t in_reply_to) {
    deck_log("link %s: error %d for message %lu: %s", link_name(s->id), (int)error->code, (unsigned long)in_reply_to,
             error->message);
    link_session_send_error(s, error->code, error->message, in_reply_to);
}

static void refuse(link_session_t *s, const char *why, uint32_t in_reply_to) {
    deckpult_v0_Error error = deckpult_v0_Error_init_zero;
    error.code = deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
    snprintf(error.message, sizeof(error.message), "%s", why);
    reply_error(s, &error, in_reply_to);
}

static void deliver(link_manager_t *m, link_session_t *s, const deckpult_v0_Envelope *msg) {
    int best = link_manager_best(m);  // >= 0: this link is READY
    if (best >= 0 && best != (int)s->id && strcmp(m->links[best].host_id, s->host_id) != 0) {
        refuse(s, "another computer is active on this deck", msg->seq);
        return;
    }
    deckpult_v0_Error error = deckpult_v0_Error_init_zero;
    if (msg->which_body == deckpult_v0_Envelope_wifi_config_tag) {
        if (s->id == LINK_WIFI) {
            refuse(s, "WifiConfig is accepted over USB or Bluetooth only", msg->seq);
        } else if (!m->wifi_capable || !m->io.wifi_config) {
            refuse(s, "this board has no Wi-Fi", msg->seq);
        } else if (!m->io.wifi_config(m->io.ctx, &msg->body.wifi_config, &error)) {
            reply_error(s, &error, msg->seq);
        }
        return;
    }
    bool layout = msg->which_body == deckpult_v0_Envelope_layout_begin_tag ||
                  msg->which_body == deckpult_v0_Envelope_layout_page_tag ||
                  msg->which_body == deckpult_v0_Envelope_layout_commit_tag;
    if (layout) m->upload_link = s->id;  // the upload now depends on this link
    bool ok = m->io.deck_message && m->io.deck_message(m->io.ctx, msg, &error);
    if (msg->which_body == deckpult_v0_Envelope_layout_commit_tag ||
        (msg->which_body == deckpult_v0_Envelope_layout_begin_tag && !ok)) {
        m->upload_link = -1;  // committed, refused or failed: nothing staged any more
    }
    if (!ok) reply_error(s, &error, msg->seq);
}

void link_manager_receive(link_manager_t *m, link_id_t link, const uint8_t *data, size_t len, uint32_t now_ms) {
    link_session_t *s = &m->links[link];
    if (s->state == LINK_SESSION_DOWN) return;
    deckpult_v0_Envelope msg = deckpult_v0_Envelope_init_zero;
    pb_istream_t is = pb_istream_from_buffer(data, len);
    if (len > LINK_MAX_ENVELOPE || !pb_decode(&is, deckpult_v0_Envelope_fields, &msg)) {
        pb_release(deckpult_v0_Envelope_fields, &msg);
        deck_log("link %s: undecodable message of %u bytes", link_name(link), (unsigned)len);
        if (link == LINK_WIFI) {  // docs/LINK.md: a malformed packet ends the connection
            link_manager_down(m, link);
            if (m->io.drop) m->io.drop(m->io.ctx, link);
        } else if (link_session_active(s)) {
            link_session_send_error(s, deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE, "cannot decode Envelope", 0);
        }
        return;
    }
    link_session_state_t before = s->state;
    uint32_t r = link_session_receive(s, &msg, now_ms);
    if (r & LINK_RX_RESTARTED) upload_lost_on(m, link);
    // WifiStatus goes out on the best link, after its HelloAck (docs/LINK.md rule 6).
    if ((r & LINK_RX_READY) && link_session_ready(s) && m->wifi_capable && link_manager_best(m) == (int)link) {
        send_wifi_status(s, &m->wifi_status);
    }
    if (s->state != before) changed(m);
    if (r & LINK_RX_DELIVER) deliver(m, s, &msg);
    pb_release(deckpult_v0_Envelope_fields, &msg);
}
