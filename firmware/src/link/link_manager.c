#include "link_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck/deck_alloc.h"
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
    m->state_link = -1;
    m->wifi_capable = info->capabilities.wifi;
    m->wifi_status.state = deckpult_v0_WifiState_WIFI_STATE_OFF;
    for (int i = 0; i < LINK_COUNT; i++)
        link_session_init(&m->links[i], (link_id_t)i, &m->info, io->send, io->send_owned, io->ctx);
}

int link_manager_best(const link_manager_t *m) {
    for (int i = 0; m->chosen[0] && i < LINK_COUNT; i++)
        if (link_session_ready(&m->links[i]) && strcmp(m->links[i].host_id, m->chosen) == 0) return i;
    for (int i = 0; i < LINK_COUNT; i++) {
        if (!link_session_ready(&m->links[i])) continue;
        // Which slot a computer gets is chance: one that wakes up must not take over from the one in use.
        for (int k = i; link_is_ble((link_id_t)k); k++)
            if (link_session_ready(&m->links[k]) && strcmp(m->links[k].host_id, m->active) == 0) return k;
        return i;
    }
    return -1;
}

bool link_manager_ready(const link_manager_t *m, link_id_t link) { return link_session_ready(&m->links[link]); }

const link_session_t *link_manager_session(const link_manager_t *m, link_id_t link) { return &m->links[link]; }

static void send_layout_state(link_manager_t *m, link_session_t *s, bool due_only);

// The best link was lost or restarted: the next best one gets a LayoutState, so a host app that was waiting on the old
// link starts again there (docs/EDITOR.md "Only one send or pull per deck runs at a time").
static bool follow_active(link_manager_t *m);
static void send_wifi_status(link_session_t *s, const deckpult_v0_WifiStatus *status);

static void follow_best(link_manager_t *m) {
    bool other = follow_active(m);
    int best = link_manager_best(m);
    if (best == m->state_link) return;
    m->state_link = best;
    if (other && m->wifi_capable) send_wifi_status(&m->links[best], &m->wifi_status);
    if (best >= 0) send_layout_state(m, &m->links[best], false);
}

// The link that carried the upload in progress is gone or restarted: the deck discards the staged pages.
static void upload_lost_on(link_manager_t *m, link_id_t link) {
    if (link == LINK_USB && m->io.firmware_link_lost) m->io.firmware_link_lost(m->io.ctx);
    if (m->upload_link != (int)link) return;
    m->upload_link = -1;
    deck_log("link %s: layout upload interrupted; staged pages discarded", link_name(link));
    if (m->io.deck_link_lost) m->io.deck_link_lost(m->io.ctx);
}

// True if another computer is active than before: nothing the last one sent for itself (volume, music, a half-sent layout) stays.
static bool follow_active(link_manager_t *m) {
    int best = link_manager_best(m);
    if (best < 0 || strcmp(m->active, m->links[best].host_id) == 0) return false;
    bool first = !m->active[0];
    snprintf(m->active, sizeof(m->active), "%s", m->links[best].host_id);
    if (first) return false;
    deck_log("links: '%s' is the active computer now", m->links[best].host_name);
    m->upload_link = -1;
    if (m->io.deck_link_lost) m->io.deck_link_lost(m->io.ctx);
    if (m->io.active_changed) m->io.active_changed(m->io.ctx);
    return true;
}

int link_manager_hosts(const link_manager_t *m, link_host_t out[LINK_COUNT]) {
    int n = 0, best = link_manager_best(m);
    for (int i = 0; i < LINK_COUNT; i++) {
        const link_session_t *s = &m->links[i];
        bool known = !link_session_ready(s) || !s->host_id[0];
        for (int k = 0; k < n && !known; k++) known = strcmp(out[k].id, s->host_id) == 0;
        if (known) continue;
        snprintf(out[n].id, sizeof(out[n].id), "%s", s->host_id);
        snprintf(out[n].name, sizeof(out[n].name), "%s", s->host_name);
        out[n++].active = strcmp(m->links[best].host_id, s->host_id) == 0;
    }
    return n;
}

void link_manager_choose(link_manager_t *m, const char *host_id) {
    snprintf(m->chosen, sizeof(m->chosen), "%s", host_id ? host_id : "");
    follow_best(m);
    changed(m);
}

bool link_manager_hid_allowed(const link_manager_t *m, link_id_t link) {
    int best = link_manager_best(m);
    if (best < 0) return true;
    const link_session_t *s = &m->links[link];
    if (link_session_ready(s)) return strcmp(s->host_id, m->links[best].host_id) == 0;
    if (link_is_ble(link)) {
        for (int i = LINK_BLE; i < LINK_BLE + LINK_BLE_COUNT; i++)
            if (link_session_ready(&m->links[i]) && strcmp(m->links[i].host_id, m->links[best].host_id) == 0) return false;
    }
    return !m->chosen[0] || strcmp(m->chosen, m->links[best].host_id) != 0;
}

void link_manager_up(link_manager_t *m, link_id_t link, uint32_t now_ms) {
    link_session_t *s = &m->links[link];
    if (s->state != LINK_SESSION_DOWN) {  // up again without down in between: treat as a new connection
        upload_lost_on(m, link);
        link_session_down(s);
    }
    link_session_up(s, now_ms);
    follow_best(m);
    changed(m);
}

void link_manager_down(link_manager_t *m, link_id_t link) {
    link_session_t *s = &m->links[link];
    if (s->state == LINK_SESSION_DOWN) return;
    if (link_session_active(s)) deck_log("link %s: closed", link_name(link));
    link_session_down(s);
    upload_lost_on(m, link);
    follow_best(m);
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
        follow_best(m);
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

bool link_manager_send_encoder_event(link_manager_t *m, const deckpult_v0_EncoderEvent *event) {
    int best = link_manager_best(m);
    if (best < 0) return false;
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_encoder_event_tag;
    e.body.encoder_event = *event;
    return link_session_send(&m->links[best], &e);
}

bool link_manager_send_question_answer(link_manager_t *m, const deckpult_v0_QuestionAnswer *answer) {
    int best = link_manager_best(m);
    if (best < 0) return false;
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_question_answer_tag;
    e.body.question_answer = *answer;
    return link_session_send(&m->links[best], &e);
}

// LayoutState on `s`; `due_only`: only if the deck owes one.
static void send_layout_state(link_manager_t *m, link_session_t *s, bool due_only) {
    if (!m->io.deck_state) return;
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_layout_state_tag;
    if (!m->io.deck_state(m->io.ctx, due_only, &e.body.layout_state)) return;
    if (!link_session_send(s, &e)) deck_log("link %s: LayoutState could not be sent", link_name(s->id));
    pb_release(deckpult_v0_LayoutState_fields, &e.body.layout_state);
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

static void answer_page(link_manager_t *m, link_session_t *s, const deckpult_v0_Envelope *msg) {
    const deckpult_v0_LayoutPageRequest *req = &msg->body.layout_page_request;
    deckpult_v0_Error error = deckpult_v0_Error_init_zero;
    uint8_t *buf = NULL;
    size_t len = 0;
    if (!m->io.deck_read_page || !m->io.deck_read_page(m->io.ctx, req, LINK_PAGE_HEADROOM, &buf, &len, &error)) {
        if (!m->io.deck_read_page) error.code = deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
        reply_error(s, &error, msg->seq);
        return;
    }
    if (!link_session_send_page(s, req->revision, req->index, buf, len))
        deck_log("link %s: page %lu could not be sent", link_name(s->id), (unsigned long)req->index);
}

#define ICON_ANSWER_MAX 4096  // bytes per IconChunk answer, as the host sends them (docs/EDITOR.md)

static void answer_icon(link_manager_t *m, link_session_t *s, const deckpult_v0_Envelope *msg) {
    const deckpult_v0_IconRequest *req = &msg->body.icon_request;
    deckpult_v0_Error error = deckpult_v0_Error_init_zero;
    deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
    e.which_body = deckpult_v0_Envelope_icon_chunk_tag;
    deckpult_v0_IconChunk *chunk = &e.body.icon_chunk;
    size_t n = 0;
    chunk->data = m->io.deck_read_icon ? deck_big_alloc(PB_BYTES_ARRAY_T_ALLOCSIZE(ICON_ANSWER_MAX)) : NULL;
    if (!chunk->data) {
        error.code = m->io.deck_read_icon ? deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED
                                          : deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
        snprintf(error.message, sizeof(error.message), "cannot read icons now");
        reply_error(s, &error, msg->seq);
        return;
    }
    if (!m->io.deck_read_icon(m->io.ctx, req, chunk->data->bytes, ICON_ANSWER_MAX, &n, &chunk->total_size, &error)) {
        reply_error(s, &error, msg->seq);
    } else {
        snprintf(chunk->icon_id, sizeof(chunk->icon_id), "%s", req->icon_id);
        chunk->offset = req->offset;
        chunk->data->size = (pb_size_t)n;
        if (!link_session_send(s, &e)) deck_log("link %s: icon %s could not be sent", link_name(s->id), req->icon_id);
    }
    free(chunk->data);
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
    if (msg->which_body == deckpult_v0_Envelope_firmware_begin_tag ||
        msg->which_body == deckpult_v0_Envelope_firmware_chunk_tag ||
        msg->which_body == deckpult_v0_Envelope_firmware_finish_tag) {
        if (!m->io.firmware) {
            refuse(s, "this firmware takes no updates", msg->seq);
            return;
        }
        deckpult_v0_Envelope e = deckpult_v0_Envelope_init_zero;
        e.which_body = deckpult_v0_Envelope_firmware_status_tag;
        m->io.firmware(m->io.ctx, msg, s->id == LINK_USB, &e.body.firmware_status);
        link_session_send(s, &e);
        return;
    }
    if (msg->which_body == deckpult_v0_Envelope_layout_page_request_tag) {
        answer_page(m, s, msg);
        return;
    }
    if (msg->which_body == deckpult_v0_Envelope_icon_request_tag) {
        answer_icon(m, s, msg);
        return;
    }
    bool upload = msg->which_body == deckpult_v0_Envelope_layout_begin_tag ||
                  msg->which_body == deckpult_v0_Envelope_layout_page_tag ||
                  msg->which_body == deckpult_v0_Envelope_layout_commit_tag ||
                  msg->which_body == deckpult_v0_Envelope_icon_chunk_tag;
    if (upload) m->upload_link = s->id;  // the upload now depends on this link
    bool ok = m->io.deck_message && m->io.deck_message(m->io.ctx, msg, &error);
    if (msg->which_body == deckpult_v0_Envelope_layout_commit_tag ||
        (msg->which_body == deckpult_v0_Envelope_layout_begin_tag && !ok)) {
        m->upload_link = -1;  // committed, refused or failed: nothing staged any more
    }
    if (!ok) reply_error(s, &error, msg->seq);
    else send_layout_state(m, s, true);  // a commit that took effect, a stored icon: before the next Pong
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
    if (r & LINK_RX_READY) follow_active(m);
    // WifiStatus goes out on the best link, after its HelloAck (docs/LINK.md rule 6).
    if ((r & LINK_RX_READY) && link_session_ready(s) && link_manager_best(m) == (int)link) {
        if (m->wifi_capable) send_wifi_status(s, &m->wifi_status);
        send_layout_state(m, s, false);
        m->state_link = (int)link;
    }
    if (s->state != before) changed(m);
    if (r & LINK_RX_DELIVER) deliver(m, s, &msg);
    pb_release(deckpult_v0_Envelope_fields, &msg);
}
