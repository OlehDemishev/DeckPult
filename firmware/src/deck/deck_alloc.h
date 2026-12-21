// Large, short-lived or pixel buffers: page and icon files, encoded envelopes, icon images. On the S3 boards they go to
// PSRAM, so the internal heap (about 38 KB free on the ES3C35P with Wi-Fi, Bluetooth and USB running) stays for the
// stacks, the Wi-Fi and Bluetooth drivers and DMA. Without PSRAM (ESP32-C3) or when it is full: the normal heap.
// Free with free() (ESP-IDF's free() takes memory from any heap). The simulator has one heap.
#pragma once

#include <stdlib.h>

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

static inline void *deck_big_alloc(size_t size) {
#if defined(ESP_PLATFORM)
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
#endif
    return malloc(size);
}
