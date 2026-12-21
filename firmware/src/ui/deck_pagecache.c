#include "deck_pagecache.h"

#include <string.h>

void pc_init(pagecache_t *pc, int slots, uint32_t min_gap_ms) {
    memset(pc, 0, sizeof(*pc));
    pc->n = slots > PC_MAX_SLOTS ? PC_MAX_SLOTS : slots;
    pc->min_gap_ms = min_gap_ms;
    for (int i = 0; i < PC_MAX_SLOTS; i++) pc->slot[i].page = -1;
}

int pc_find(const pagecache_t *pc, int16_t page) {
    for (int i = 0; i < pc->n; i++)
        if (pc->slot[i].page == page) return i;
    return -1;
}

int pc_get(pagecache_t *pc, int16_t page) {
    int i = pc_find(pc, page);
    if (i < 0 || !pc->slot[i].complete) return -1;
    pc->slot[i].stamp = ++pc->clock;
    return i;
}

void pc_invalidate_page(pagecache_t *pc, int16_t page) {
    int i = pc_find(pc, page);
    if (i < 0) return;
    pc->slot[i].complete = false;
    pc->slot[i].bands_done = 0;
    if (page >= 0 && page < PC_MAX_PAGES) {
        uint32_t t = pc->last_done_ms[page] + pc->min_gap_ms;
        if ((int32_t)(t - pc->retry_at_ms[page]) > 0) pc->retry_at_ms[page] = t;
    }
}

void pc_invalidate_all(pagecache_t *pc) {
    for (int i = 0; i < pc->n; i++) {
        pc->slot[i].complete = false;
        pc->slot[i].bands_done = 0;
        pc->slot[i].page = -1;  // the page numbering itself may have changed
    }
    memset(pc->retry_at_ms, 0, sizeof(pc->retry_at_ms));
}

int pc_next_missing(const pagecache_t *pc, const int16_t *want, int n, uint32_t now_ms) {
    for (int k = 0; k < n; k++) {
        int16_t p = want[k];
        if (p < 0) continue;
        int i = pc_find(pc, p);
        if (i >= 0 && pc->slot[i].complete) continue;
        if (p < PC_MAX_PAGES && (int32_t)(now_ms - pc->retry_at_ms[p]) < 0) continue;  // backing off
        return p;
    }
    return -1;
}

int pc_acquire(pagecache_t *pc, int16_t page, const int16_t *keep, int nkeep) {
    int i = pc_find(pc, page);
    if (i >= 0) {  // start this picture over
        pc->slot[i].complete = false;
        pc->slot[i].bands_done = 0;
        pc->slot[i].stamp = ++pc->clock;
        return i;
    }
    int best = -1;
    for (int s = 0; s < pc->n; s++) {
        bool kept = false;
        for (int k = 0; k < nkeep; k++)
            if (pc->slot[s].page >= 0 && pc->slot[s].page == keep[k]) kept = true;
        if (kept) continue;
        if (pc->slot[s].page < 0) {  // free beats everything
            best = s;
            break;
        }
        if (best < 0 || pc->slot[s].stamp < pc->slot[best].stamp) best = s;
    }
    if (best < 0) return -1;
    pc->slot[best].page = page;
    pc->slot[best].complete = false;
    pc->slot[best].bands_done = 0;
    pc->slot[best].stamp = ++pc->clock;
    return best;
}

bool pc_piece_done(pagecache_t *pc, int slot, int total, uint32_t now_ms) {
    if (slot < 0 || slot >= pc->n) return false;
    pc_slot_t *s = &pc->slot[slot];
    if (++s->bands_done >= total) {
        s->complete = true;
        if (s->page >= 0 && s->page < PC_MAX_PAGES) {
            pc->last_done_ms[s->page] = now_ms;
            pc->retry_at_ms[s->page] = 0;
        }
        return true;
    }
    return false;
}
