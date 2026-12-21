// Which page picture lives in which slot (pure C). The pictures themselves are owned by the display driver; this keeps
// the books: LRU order, partly rendered pictures, invalidation by page, and a back-off so a page that changes every
// second is not re-rendered every second.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC_MAX_SLOTS 8
#define PC_MAX_PAGES 64

typedef struct {
    int16_t page;       // -1 = free
    uint8_t bands_done; // pieces rendered so far
    bool complete;
    uint32_t stamp;     // LRU: higher = used more recently
} pc_slot_t;

typedef struct {
    pc_slot_t slot[PC_MAX_SLOTS];
    int n;
    uint32_t clock;
    uint32_t retry_at_ms[PC_MAX_PAGES];  // an invalidated page is not rendered again before this time
    uint32_t min_gap_ms;                 // minimum time between two invalidation-driven renders of a page
    uint32_t last_done_ms[PC_MAX_PAGES];
} pagecache_t;

void pc_init(pagecache_t *pc, int slots, uint32_t min_gap_ms);
// Slot with a COMPLETE picture of `page` (marks it recently used), or -1.
int pc_get(pagecache_t *pc, int16_t page);
// Slot holding `page` complete or partial, or -1; does not change the LRU.
int pc_find(const pagecache_t *pc, int16_t page);
void pc_invalidate_page(pagecache_t *pc, int16_t page);
void pc_invalidate_all(pagecache_t *pc);
// Next page of `want[0..n)` that has no complete picture and may be rendered now; -1 if none.
int pc_next_missing(const pagecache_t *pc, const int16_t *want, int n, uint32_t now_ms);
// Slot to render `page` into: the one already holding it (restarted if it was complete) or the least recently used
// slot whose page is not in `keep[0..nkeep)`. -1 if every slot is kept. Starts a fresh picture (bands_done = 0).
int pc_acquire(pagecache_t *pc, int16_t page, const int16_t *keep, int nkeep);
// One more piece done; `total` pieces make a picture. Returns true when the picture is complete.
bool pc_piece_done(pagecache_t *pc, int slot, int total, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
