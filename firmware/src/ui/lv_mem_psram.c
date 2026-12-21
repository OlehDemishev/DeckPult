// LVGL's heap on boards with PSRAM (lv_conf.h: LV_STDLIB_CUSTOM). Widgets are many small blocks; with the C library heap
// they all land in internal RAM, next to what Bluetooth and Wi-Fi allocate when a computer connects. Preparing the
// picture of a neighbour page builds a second set of widgets, which was enough to make the Bluetooth controller run out
// of memory ("BLE_INIT: Malloc failed"). So LVGL takes PSRAM first and internal RAM only if that is full.
// LVGL runs on the loop task only and never while the flash cache is off, so PSRAM is safe for it.
#include "lvgl.h"

#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM
#include <esp_heap_caps.h>
#include <string.h>

#define CAPS_FIRST (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define CAPS_THEN (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) {
    (void)mem;
    (void)bytes;
    return NULL;
}
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }
void *lv_malloc_core(size_t size) { return heap_caps_malloc_prefer(size, 2, CAPS_FIRST, CAPS_THEN); }
void *lv_realloc_core(void *p, size_t size) { return heap_caps_realloc_prefer(p, size, 2, CAPS_FIRST, CAPS_THEN); }
void lv_free_core(void *p) { heap_caps_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *mon) { memset(mon, 0, sizeof(*mon)); }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
#endif
