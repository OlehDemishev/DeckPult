#include "json_proto.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "pb_decode.h"  // pb_release

using nlohmann::json;

namespace {

[[noreturn]] void bad(const std::string &field, const std::string &why) {
    throw std::runtime_error("JSON field '" + field + "': " + why);
}

template <size_t N>
void str(const json &j, const char *key, char (&out)[N], bool *has = nullptr) {
    if (!j.contains(key)) return;
    if (!j[key].is_string()) bad(key, "must be a string");
    std::string s = j[key].get<std::string>();
    if (s.size() >= N) bad(key, "longer than " + std::to_string(N - 1) + " bytes");
    std::memcpy(out, s.c_str(), s.size() + 1);
    if (has) *has = true;
}

uint32_t u32(const json &j, const char *key, bool *has = nullptr) {
    if (!j.contains(key)) return 0;
    if (!j[key].is_number_unsigned() && !(j[key].is_number_integer() && j[key].get<int64_t>() >= 0))
        bad(key, "must be an unsigned integer");
    if (has) *has = true;
    return j[key].get<uint32_t>();
}

// Enum by name ("TILE_KIND_HID") or number.
template <typename E>
E enum_value(const json &j, const char *key, std::initializer_list<std::pair<const char *, E>> names) {
    if (!j.contains(key)) return names.begin()->second;
    if (j[key].is_number_integer()) return (E)j[key].get<int>();
    if (j[key].is_string()) {
        for (const auto &n : names)
            if (j[key] == n.first) return n.second;
    }
    bad(key, "unknown value " + j[key].dump());
}

template <typename T>
T *alloc_array(size_t count) {
    T *p = static_cast<T *>(std::calloc(count ? count : 1, sizeof(T)));
    if (!p) throw std::bad_alloc();
    return p;
}

void hid_actions(const json &j, pb_size_t *count, deckpult_v0_HidAction **out) {
    if (!j.contains("hidActions")) return;
    const json &list = j["hidActions"];
    *out = alloc_array<deckpult_v0_HidAction>(list.size());
    *count = (pb_size_t)list.size();
    for (size_t i = 0; i < list.size(); i++) {
        const json &a = list[i];
        deckpult_v0_HidAction *h = &(*out)[i];
        if (a.contains("hotkey")) {
            h->which_kind = deckpult_v0_HidAction_hotkey_tag;
            h->kind.hotkey.modifiers = u32(a["hotkey"], "modifiers");
            const json &keys = a["hotkey"].value("keycodes", json::array());
            if (keys.size() > 6) bad("keycodes", "more than 6");
            for (const auto &k : keys) h->kind.hotkey.keycodes[h->kind.hotkey.keycodes_count++] = k.get<uint32_t>();
        } else if (a.contains("text")) {
            h->which_kind = deckpult_v0_HidAction_text_tag;
            h->kind.text = strdup(a["text"].get<std::string>().c_str());
        } else if (a.contains("media")) {
            h->which_kind = deckpult_v0_HidAction_media_tag;
            h->kind.media = enum_value<deckpult_v0_MediaKey>(
                a, "media",
                {{"MEDIA_KEY_UNSPECIFIED", deckpult_v0_MediaKey_MEDIA_KEY_UNSPECIFIED},
                 {"MEDIA_KEY_PLAY_PAUSE", deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE},
                 {"MEDIA_KEY_NEXT", deckpult_v0_MediaKey_MEDIA_KEY_NEXT},
                 {"MEDIA_KEY_PREV", deckpult_v0_MediaKey_MEDIA_KEY_PREV},
                 {"MEDIA_KEY_VOLUME_UP", deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_UP},
                 {"MEDIA_KEY_VOLUME_DOWN", deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_DOWN},
                 {"MEDIA_KEY_MUTE", deckpult_v0_MediaKey_MEDIA_KEY_MUTE}});
        } else {
            bad("hidActions", "each entry needs hotkey, text or media");
        }
    }
}

void delays(const json &j, pb_size_t *count, uint32_t **out) {
    if (!j.contains("delaysMs")) return;
    const json &list = j["delaysMs"];
    *out = alloc_array<uint32_t>(list.size());
    *count = (pb_size_t)list.size();
    for (size_t i = 0; i < list.size(); i++) (*out)[i] = list[i].get<uint32_t>();
}

void tile(const json &j, deckpult_v0_Tile *t) {
    str(j, "keyId", t->key_id);
    t->col = u32(j, "col");
    t->row = u32(j, "row");
    t->col_span = u32(j, "colSpan");
    t->row_span = u32(j, "rowSpan");
    t->kind = enum_value<deckpult_v0_TileKind>(j, "kind",
                                               {{"TILE_KIND_UNSPECIFIED", deckpult_v0_TileKind_TILE_KIND_UNSPECIFIED},
                                                {"TILE_KIND_HID", deckpult_v0_TileKind_TILE_KIND_HID},
                                                {"TILE_KIND_HOST", deckpult_v0_TileKind_TILE_KIND_HOST},
                                                {"TILE_KIND_FOLDER", deckpult_v0_TileKind_TILE_KIND_FOLDER},
                                                {"TILE_KIND_TOGGLE", deckpult_v0_TileKind_TILE_KIND_TOGGLE},
                                                {"TILE_KIND_WIDGET", deckpult_v0_TileKind_TILE_KIND_WIDGET},
                                                {"TILE_KIND_ENCODER", deckpult_v0_TileKind_TILE_KIND_ENCODER}});
    str(j, "label", t->label);
    str(j, "iconId", t->icon_id);
    t->bg_color = u32(j, "bgColor");
    hid_actions(j, &t->hid_actions_count, &t->hid_actions);
    delays(j, &t->delays_ms_count, &t->delays_ms);
    str(j, "targetPageId", t->target_page_id);
    if (j.contains("toggleOn")) {
        const json &on = j["toggleOn"];
        t->toggle_on = alloc_array<deckpult_v0_ToggleOn>(1);
        str(on, "label", t->toggle_on->label);
        str(on, "iconId", t->toggle_on->icon_id);
        t->toggle_on->bg_color = u32(on, "bgColor");
        hid_actions(on, &t->toggle_on->hid_actions_count, &t->toggle_on->hid_actions);
        delays(on, &t->toggle_on->delays_ms_count, &t->toggle_on->delays_ms);
    }
}

void page(const json &j, deckpult_v0_Page *p) {
    str(j, "pageId", p->page_id);
    str(j, "name", p->name);
    p->mode = enum_value<deckpult_v0_PageMode>(
        j, "mode",
        {{"PAGE_MODE_UNSPECIFIED", deckpult_v0_PageMode_PAGE_MODE_UNSPECIFIED},
         {"PAGE_MODE_GRID", deckpult_v0_PageMode_PAGE_MODE_GRID},
         {"PAGE_MODE_RING", deckpult_v0_PageMode_PAGE_MODE_RING},
         {"PAGE_MODE_CAROUSEL", deckpult_v0_PageMode_PAGE_MODE_CAROUSEL},
         {"PAGE_MODE_SINGLE_WIDGET", deckpult_v0_PageMode_PAGE_MODE_SINGLE_WIDGET}});
    p->cols = u32(j, "cols");
    p->rows = u32(j, "rows");
    if (j.contains("tiles")) {
        const json &tiles = j["tiles"];
        p->tiles = alloc_array<deckpult_v0_Tile>(tiles.size());
        p->tiles_count = (pb_size_t)tiles.size();
        for (size_t i = 0; i < tiles.size(); i++) tile(tiles[i], &p->tiles[i]);
    }
    if (j.contains("swipes")) {
        const json &swipes = j["swipes"];
        p->swipes = alloc_array<deckpult_v0_SwipeBinding>(swipes.size());
        p->swipes_count = (pb_size_t)swipes.size();
        for (size_t i = 0; i < swipes.size(); i++) {
            const json &s = swipes[i];
            deckpult_v0_SwipeBinding *b = &p->swipes[i];
            b->direction = enum_value<deckpult_v0_SwipeDirection>(
                s, "direction",
                {{"SWIPE_DIRECTION_UNSPECIFIED", deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UNSPECIFIED},
                 {"SWIPE_DIRECTION_LEFT", deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT},
                 {"SWIPE_DIRECTION_RIGHT", deckpult_v0_SwipeDirection_SWIPE_DIRECTION_RIGHT},
                 {"SWIPE_DIRECTION_UP", deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UP},
                 {"SWIPE_DIRECTION_DOWN", deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN}});
            b->action = enum_value<deckpult_v0_SwipeAction>(
                s, "action",
                {{"SWIPE_ACTION_UNSPECIFIED", deckpult_v0_SwipeAction_SWIPE_ACTION_UNSPECIFIED},
                 {"SWIPE_ACTION_NONE", deckpult_v0_SwipeAction_SWIPE_ACTION_NONE},
                 {"SWIPE_ACTION_NEXT_PAGE", deckpult_v0_SwipeAction_SWIPE_ACTION_NEXT_PAGE},
                 {"SWIPE_ACTION_PREV_PAGE", deckpult_v0_SwipeAction_SWIPE_ACTION_PREV_PAGE},
                 {"SWIPE_ACTION_BACK", deckpult_v0_SwipeAction_SWIPE_ACTION_BACK},
                 {"SWIPE_ACTION_OPEN_PAGE", deckpult_v0_SwipeAction_SWIPE_ACTION_OPEN_PAGE},
                 {"SWIPE_ACTION_HID", deckpult_v0_SwipeAction_SWIPE_ACTION_HID}});
            str(s, "targetPageId", b->target_page_id);
            hid_actions(s, &b->hid_actions_count, &b->hid_actions);
            delays(s, &b->delays_ms_count, &b->delays_ms);
        }
    }
}

// Proto3 JSON bytes: standard base64 (padding optional).
std::vector<uint8_t> base64(const std::string &field, const std::string &text) {
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : text) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=') break;
        else bad(field, "not base64");
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)(acc >> bits));
        }
    }
    return out;
}

void body(const json &j, deckpult_v0_Envelope *e) {
    if (j.contains("layoutBegin")) {
        const json &b = j["layoutBegin"];
        e->which_body = deckpult_v0_Envelope_layout_begin_tag;
        str(b, "layoutId", e->body.layout_begin.layout_id);
        e->body.layout_begin.revision = u32(b, "revision");
        e->body.layout_begin.page_count = u32(b, "pageCount");
        str(b, "startPageId", e->body.layout_begin.start_page_id);
        e->body.layout_begin.rotation = u32(b, "rotation");
        str(b, "wallpaper", e->body.layout_begin.wallpaper);
        e->body.layout_begin.transition = enum_value<deckpult_v0_PageTransition>(
            b, "transition",
            {{"PAGE_TRANSITION_UNSPECIFIED", deckpult_v0_PageTransition_PAGE_TRANSITION_UNSPECIFIED},
             {"PAGE_TRANSITION_SLIDE", deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE},
             {"PAGE_TRANSITION_FADE", deckpult_v0_PageTransition_PAGE_TRANSITION_FADE},
             {"PAGE_TRANSITION_ZOOM", deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM},
             {"PAGE_TRANSITION_NONE", deckpult_v0_PageTransition_PAGE_TRANSITION_NONE}});
    } else if (j.contains("layoutPage")) {
        const json &p = j["layoutPage"];
        e->which_body = deckpult_v0_Envelope_layout_page_tag;
        e->body.layout_page.revision = u32(p, "revision");
        e->body.layout_page.index = u32(p, "index");
        if (p.contains("page")) {
            e->body.layout_page.has_page = true;
            page(p["page"], &e->body.layout_page.page);
        }
    } else if (j.contains("layoutCommit")) {
        e->which_body = deckpult_v0_Envelope_layout_commit_tag;
        e->body.layout_commit.revision = u32(j["layoutCommit"], "revision");
    } else if (j.contains("tileUpdate")) {
        const json &u = j["tileUpdate"];
        deckpult_v0_TileUpdate *t = &e->body.tile_update;
        e->which_body = deckpult_v0_Envelope_tile_update_tag;
        str(u, "pageId", t->page_id);
        str(u, "keyId", t->key_id);
        str(u, "label", t->label, &t->has_label);
        str(u, "valueText", t->value_text, &t->has_value_text);
        str(u, "iconId", t->icon_id, &t->has_icon_id);
        t->bg_color = u32(u, "bgColor", &t->has_bg_color);
        if (u.contains("progress")) t->has_progress = true, t->progress = u["progress"].get<float>();
        if (u.contains("toggleState")) t->has_toggle_state = true, t->toggle_state = u["toggleState"].get<bool>();
    } else if (j.contains("settingsUpdate")) {
        const json &s = j["settingsUpdate"];
        deckpult_v0_SettingsUpdate *o = &e->body.settings_update;
        e->which_body = deckpult_v0_Envelope_settings_update_tag;
        o->brightness = u32(s, "brightness", &o->has_brightness);
        o->sleep_after_s = u32(s, "sleepAfterS", &o->has_sleep_after_s);
        str(s, "screensaver", o->screensaver, &o->has_screensaver);
        o->clock_s = u32(s, "clockS", &o->has_clock_s);
        str(s, "hostSwitchMode", o->host_switch_mode, &o->has_host_switch_mode);
        str(s, "language", o->language, &o->has_language);
        if (s.contains("light")) o->has_light = true, o->light = s["light"].get<bool>();
    } else if (j.contains("screenPower")) {
        e->which_body = deckpult_v0_Envelope_screen_power_tag;
        e->body.screen_power.on = j["screenPower"].value("on", false);
    } else if (j.contains("activePage")) {
        e->which_body = deckpult_v0_Envelope_active_page_tag;
        str(j["activePage"], "pageId", e->body.active_page.page_id);
    } else if (j.contains("question")) {
        const json &q = j["question"];
        e->which_body = deckpult_v0_Envelope_question_tag;
        auto *o = static_cast<deckpult_v0_Question *>(std::calloc(1, sizeof(deckpult_v0_Question)));
        if (!o) throw std::bad_alloc();
        e->body.question = o;
        str(q, "id", o->id);
        str(q, "title", o->title);
        str(q, "source", o->source);
        str(q, "text", o->text);
        str(q, "open", o->open);
        str(q, "next", o->next);
        str(q, "back", o->back);
        o->show = q.value("show", false);
        auto list = [&](const char *name, auto &out, pb_size_t &count) {
            const json &all = q.value(name, json::array());
            if (all.size() > std::size(out)) bad(name, "too many");
            for (const json &one : all)
                std::snprintf(out[count++], sizeof(out[0]), "%s", one.get<std::string>().c_str());
        };
        list("answers", o->answers, o->answers_count);
        list("pageIds", o->page_ids, o->page_ids_count);
    } else if (j.contains("ping")) {
        e->which_body = deckpult_v0_Envelope_ping_tag;
        e->body.ping.timestamp_ms = j["ping"].value("timestampMs", (uint64_t)0);
    } else if (j.contains("pong")) {
        e->which_body = deckpult_v0_Envelope_pong_tag;
        e->body.pong.timestamp_ms = j["pong"].value("timestampMs", (uint64_t)0);
    } else if (j.contains("helloAck")) {
        const json &a = j["helloAck"];
        deckpult_v0_HelloAck *o = &e->body.hello_ack;
        e->which_body = deckpult_v0_Envelope_hello_ack_tag;
        o->protocol_version = a.contains("protocolVersion") ? u32(a, "protocolVersion") : 1;
        str(a, "hostName", o->host_name);
        str(a, "appVersion", o->app_version);
        str(a, "hostId", o->host_id);
        o->firmware_update_available = a.value("firmwareUpdateAvailable", false);
    } else if (j.contains("wifiConfig")) {
        const json &c = j["wifiConfig"];
        deckpult_v0_WifiConfig *o = &e->body.wifi_config;
        e->which_body = deckpult_v0_Envelope_wifi_config_tag;
        str(c, "ssid", o->ssid);
        str(c, "password", o->password);
        str(c, "hostId", o->host_id);
        str(c, "hostAddress", o->host_address);
        o->port = u32(c, "port");
        if (c.contains("linkKey")) {  // hex
            std::string hex = c["linkKey"].get<std::string>();
            if (hex.size() % 2 || hex.size() / 2 > sizeof(o->link_key.bytes)) bad("linkKey", "hex, at most 32 bytes");
            for (size_t i = 0; i < hex.size(); i += 2)
                o->link_key.bytes[i / 2] = (uint8_t)std::stoul(hex.substr(i, 2), nullptr, 16);
            o->link_key.size = (pb_size_t)(hex.size() / 2);
        }
    } else if (j.contains("iconChunk")) {
        const json &c = j["iconChunk"];
        deckpult_v0_IconChunk *o = &e->body.icon_chunk;
        e->which_body = deckpult_v0_Envelope_icon_chunk_tag;
        str(c, "iconId", o->icon_id);
        o->offset = u32(c, "offset");
        o->total_size = u32(c, "totalSize");
        if (c.contains("data")) {
            std::vector<uint8_t> data = base64("data", c["data"].get<std::string>());
            o->data = static_cast<pb_bytes_array_t *>(std::malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(data.size())));
            if (!o->data) throw std::bad_alloc();
            o->data->size = (pb_size_t)data.size();
            if (!data.empty()) std::memcpy(o->data->bytes, data.data(), data.size());
        }
    } else if (j.contains("layoutPageRequest")) {
        e->which_body = deckpult_v0_Envelope_layout_page_request_tag;
        e->body.layout_page_request.revision = u32(j["layoutPageRequest"], "revision");
        e->body.layout_page_request.index = u32(j["layoutPageRequest"], "index");
    } else if (j.contains("iconRequest")) {
        e->which_body = deckpult_v0_Envelope_icon_request_tag;
        str(j["iconRequest"], "iconId", e->body.icon_request.icon_id);
        e->body.icon_request.offset = u32(j["iconRequest"], "offset");
    } else {
        bad("(envelope)", "expected layoutBegin, layoutPage, layoutCommit, tileUpdate, settingsUpdate, activePage, question, "
                          "ping, pong, helloAck, wifiConfig, iconChunk, layoutPageRequest or iconRequest");
    }
}

}  // namespace

void envelope_from_json(const json &j, deckpult_v0_Envelope *out) {
    std::memset(out, 0, sizeof(*out));
    try {
        out->seq = u32(j, "seq");
        out->ack = u32(j, "ack");
        body(j, out);
    } catch (...) {
        pb_release(deckpult_v0_Envelope_fields, out);
        throw;
    }
}

std::string envelope_summary(const deckpult_v0_Envelope &e) {
    char buf[1800];
    switch (e.which_body) {
        case deckpult_v0_Envelope_hello_tag:
            std::snprintf(buf, sizeof(buf), "hello %s transport %d", e.body.hello.device_id, (int)e.body.hello.transport);
            break;
        case deckpult_v0_Envelope_pong_tag:
            std::snprintf(buf, sizeof(buf), "pong %llu", (unsigned long long)e.body.pong.timestamp_ms);
            break;
        case deckpult_v0_Envelope_key_event_tag:
            std::snprintf(buf, sizeof(buf), "key_event %s/%s %d", e.body.key_event.page_id, e.body.key_event.key_id,
                          (int)e.body.key_event.press);
            break;
        case deckpult_v0_Envelope_question_answer_tag:
            std::snprintf(buf, sizeof(buf), "question_answer %s %d", e.body.question_answer.id,
                          (int)e.body.question_answer.action);
            break;
        case deckpult_v0_Envelope_wifi_status_tag:
            std::snprintf(buf, sizeof(buf), "wifi_status %d", (int)e.body.wifi_status.state);
            break;
        case deckpult_v0_Envelope_error_tag:
            std::snprintf(buf, sizeof(buf), "error %d re %lu", (int)e.body.error.code,
                          (unsigned long)e.body.error.in_reply_to);
            break;
        case deckpult_v0_Envelope_layout_state_tag: {
            const deckpult_v0_LayoutState &st = e.body.layout_state;
            std::string missing;
            for (pb_size_t i = 0; i < st.missing_icons_count; i++) missing += std::string(i ? "," : "") + st.missing_icons[i];
            std::snprintf(buf, sizeof(buf), "layout_state %s %lu %lu%s%s", st.layout_id, (unsigned long)st.revision,
                          (unsigned long)st.page_count, missing.empty() ? "" : " missing ", missing.c_str());
            break;
        }
        case deckpult_v0_Envelope_layout_page_tag:
            std::snprintf(buf, sizeof(buf), "layout_page %lu/%lu %s", (unsigned long)e.body.layout_page.revision,
                          (unsigned long)e.body.layout_page.index, e.body.layout_page.page.page_id);
            break;
        case deckpult_v0_Envelope_icon_chunk_tag:
            std::snprintf(buf, sizeof(buf), "icon_chunk %s %lu+%u/%lu", e.body.icon_chunk.icon_id,
                          (unsigned long)e.body.icon_chunk.offset,
                          e.body.icon_chunk.data ? (unsigned)e.body.icon_chunk.data->size : 0u,
                          (unsigned long)e.body.icon_chunk.total_size);
            break;
        default: std::snprintf(buf, sizeof(buf), "body %u", (unsigned)e.which_body);
    }
    return buf;
}
