// The USB data port (device_link.h, docs/LINK.md "USB").
//
// One task (usb_io) owns the port:
// - Send: every writer (loop task: frames; any task: log lines) puts a whole unit into one ring buffer under a spinlock,
//   or drops it whole if it does not fit. The task drains the ring only as far as the port can take it now
//   (availableForWrite), so no writer ever waits for a computer that does not read, and a frame and a log line can
//   never be interleaved, whichever tasks they come from. While the port is closed, the ring is emptied.
// - Receive: the task reads the port into the frame decoder; whole envelopes go to loop() through a queue. Their memory
//   counts against the shared receive budget (link_rx_alloc). When the budget is nearly used up, the task stops reading
//   and lets the bytes wait in the port's own receive buffer until loop() caught up.
//
// Ports: S3 boards use the TinyUSB CDC port next to HID (`DataSerial`, usb_hid.cpp); the ESP32-C3 uses its USB
// Serial/JTAG port (`Serial`, HWCDC). The log shares the port on the ES3C35P and the ESP32-C3 (DECKPULT_LOG_ON_DATA_PORT);
// the 7B logs on UART0.
#include <Arduino.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <string.h>

#include "deckpult_board.h"
#include "device_link.h"
#include "link/link_session.h"  // LINK_MAX_SEND
#include "log.h"

#if DECKPULT_USB_HID
#include <USB.h>
extern USBCDC DataSerial;  // usb_hid.cpp
#define DATA_PORT DataSerial
#else
#define DATA_PORT Serial  // ESP32-C3: HWCDC (ARDUINO_USB_MODE=1, ARDUINO_USB_CDC_ON_BOOT=1)
#endif

namespace {

#if DECKPULT_PSRAM
constexpr size_t kRxBudget = 256 * 1024;  // PSRAM: several full layout pages may wait for loop()
constexpr uint32_t kRxCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
constexpr size_t kTxRing = 8 * 1024;
#else
// ESP32-C3: one envelope of the maximum size (33 024 + 4 bytes of CRC) while it grows from 8 KB (realloc holds both
// blocks for a moment: 41 KB), or one finished maximum envelope plus small ones. See firmware/README.md, "Memory".
constexpr size_t kRxBudget = 44 * 1024;
constexpr uint32_t kRxCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr size_t kTxRing = 4 * 1024;
#endif
constexpr size_t kPortRxBuffer = 4096;  // bytes the core's driver queues for us (default 256)
constexpr size_t kInboxDepth = 16;
constexpr size_t kBigMax = 4;  // large envelopes waiting (usb_link_send_owned)
constexpr uint32_t kTaskStack = 4096;
constexpr UBaseType_t kTaskPriority = 3;  // above loop() (1): the port's receive buffer is emptied even while loop()
                                          // writes flash; below TinyUSB / the network stack

std::atomic<size_t> rx_used{0};

// Counts the realloc peak too: the old block stays until the new one holds its bytes.
void *rx_grow(void *, void *p, size_t old_size, size_t new_size) {
    size_t before = rx_used.fetch_add(new_size);
    if (before + new_size > kRxBudget) {
        rx_used.fetch_sub(new_size);
        return nullptr;
    }
    void *q = heap_caps_realloc(p, new_size, kRxCaps);
    rx_used.fetch_sub(q ? old_size : new_size);
    return q;
}

void rx_release(void *, void *p, size_t size) {
    heap_caps_free(p);
    rx_used.fetch_sub(size);
}

// ---- Send ring ---------------------------------------------------------------------------------------------------------
uint8_t tx_ring[kTxRing];
size_t tx_head, tx_tail;  // head: next free byte (writers), tail: next byte to send (task); both modulo kTxRing
portMUX_TYPE tx_lock = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t io_task;
std::atomic<bool> port_open{false};

// Large envelopes are not copied into the ring: each waits with the ring position it was queued at (`mark`), and the
// task frames it on the way out once the ring has been sent up to there. Log lines and frames queued meanwhile follow
// it, so nothing is interleaved and the order of the calls is kept.
struct Big {
    uint8_t *data;
    size_t len;
    size_t mark;
};
Big big[kBigMax];
size_t big_head, big_tail;  // under tx_lock
// Task only: the large envelope being written.
link_frame_writer_t writer;
bool writing;
uint8_t wbuf[256];
size_t wlen, woff;

bool tx_put(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t n = alen + blen;
    bool ok = false;
    portENTER_CRITICAL_SAFE(&tx_lock);
    size_t used = tx_head - tx_tail;
    if (n <= kTxRing - used) {
        for (size_t i = 0; i < n; i++) tx_ring[(tx_head + i) % kTxRing] = i < alen ? a[i] : b[i - alen];
        tx_head += n;
        ok = true;
    }
    portEXIT_CRITICAL_SAFE(&tx_lock);
    if (ok && io_task) xTaskNotifyGive(io_task);
    return ok;
}

// Task only. Takes the front large envelope off the queue and frees it (outside the lock: the heap has its own).
void big_pop() {
    portENTER_CRITICAL(&tx_lock);
    uint8_t *data = big_tail != big_head ? big[big_tail++ % kBigMax].data : nullptr;
    portEXIT_CRITICAL(&tx_lock);
    free(data);
    writing = false;
    wlen = woff = 0;
}

void tx_clear() {
    portENTER_CRITICAL(&tx_lock);
    tx_tail = tx_head;
    size_t waiting = big_head - big_tail;
    portEXIT_CRITICAL(&tx_lock);
    while (waiting--) big_pop();
    writing = false;
}

// Writes the large envelope being sent as far as the port takes it. True when it is done.
bool big_drain() {
    for (;;) {
        if (woff == wlen) {
            wlen = link_frame_writer_next(&writer, wbuf, sizeof(wbuf));
            woff = 0;
            if (!wlen) {
                big_pop();
                return true;
            }
        }
        int room = DATA_PORT.availableForWrite();
        if (room <= 0) return false;
        size_t n = DATA_PORT.write(wbuf + woff, wlen - woff < (size_t)room ? wlen - woff : (size_t)room);
        if (!n) return false;
        woff += n;
    }
}

void tx_drain() {
    for (;;) {
        if (writing && !big_drain()) return;
        portENTER_CRITICAL(&tx_lock);
        size_t used = tx_head - tx_tail;
        size_t start = tx_tail % kTxRing;
        bool has_big = big_tail != big_head;
        Big next = has_big ? big[big_tail % kBigMax] : Big{};
        portEXIT_CRITICAL(&tx_lock);
        if (has_big) {
            if (next.mark == tx_tail) {  // everything queued before it has gone out
                link_frame_writer_init(&writer, next.data, next.len);
                writing = true;
                wlen = woff = 0;
                continue;
            }
            used = next.mark - tx_tail;
        }
        if (!used) return;
        size_t chunk = used < kTxRing - start ? used : kTxRing - start;
        int room = DATA_PORT.availableForWrite();
        if (room <= 0) return;
        if (chunk > (size_t)room) chunk = (size_t)room;
        size_t n = DATA_PORT.write(tx_ring + start, chunk);
        if (!n) return;
        portENTER_CRITICAL(&tx_lock);
        tx_tail += n;
        portEXIT_CRITICAL(&tx_lock);
    }
}

// ---- Receive -----------------------------------------------------------------------------------------------------------
bool rx_enabled;
link_frame_decoder_t decoder;
QueueHandle_t inbox;
std::atomic<uint32_t> dropped{0};
std::atomic<int> port_event{0};

bool got_frame(void *, uint8_t *data, size_t len, size_t capacity) {
    link_rx_t rx = {data, (uint32_t)len, (uint32_t)capacity};
    if (xQueueSend(inbox, &rx, 0) == pdTRUE) return true;  // loop() frees it
    dropped++;
    return false;
}

void io_main(void *) {
    uint8_t buf[256];
    for (;;) {
        bool open = (bool)DATA_PORT;
        if (open != port_open.load()) {
            port_open = open;
            if (!open) {
                tx_clear();  // nothing stale for the next program that opens the port
                link_frame_decoder_reset(&decoder);
            }
#if DECKPULT_USB_HID  // S3: DTR is a real signal. The C3's "connected" only means the host read recently.
            port_event = open ? 1 : -1;
#endif
        }
        for (int i = 0; i < 16; i++) {
            if (rx_enabled && rx_used.load() + 1024 > kRxBudget) break;  // let loop() catch up; bytes wait in the port
            int n = DATA_PORT.available();
            if (n <= 0) break;
            n = (int)DATA_PORT.read(buf, n < (int)sizeof(buf) ? (size_t)n : sizeof(buf));
            if (n <= 0) break;
            if (rx_enabled) link_frame_decoder_feed(&decoder, buf, (size_t)n, got_frame, nullptr);
        }
        if (open) tx_drain();
        else tx_clear();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
    }
}

}  // namespace

const link_alloc_t link_rx_alloc = {nullptr, rx_grow, rx_release};

void link_rx_free(link_rx_t *rx) {
    if (rx->data) link_alloc_release(&link_rx_alloc, rx->data, rx->cap);
    rx->data = nullptr;
}

size_t link_rx_budget_used(void) { return rx_used.load(); }

bool usb_link_start(bool data) {
    rx_enabled = data;
    link_frame_decoder_init(&decoder, &link_rx_alloc, LINK_MAX_ENVELOPE);
    inbox = xQueueCreate(kInboxDepth, sizeof(link_rx_t));
    DATA_PORT.setRxBufferSize(kPortRxBuffer);
    DATA_PORT.setTxTimeoutMs(0);  // never wait inside write(); the ring holds what the port cannot take yet
    DATA_PORT.begin(115200);
#if DECKPULT_LOG_ON_DATA_PORT
    // Nothing else may write to this port: the ROM printf path (ets_printf) would put bytes between our units.
    DATA_PORT.setDebugOutput(false);
#endif
    return xTaskCreate(io_main, "usb_io", kTaskStack, nullptr, kTaskPriority, &io_task) == pdPASS && inbox;
}

void usb_link_log(const char *text, size_t len) {
#if DECKPULT_LOG_ON_DATA_PORT
    static const uint8_t end = 0;  // docs/LINK.md: 0x00 after every log line, so the app shows it at once
    if (!port_open) return;
    tx_put(reinterpret_cast<const uint8_t *>(text), len, &end, rx_enabled ? 1 : 0);
#else
    (void)text;
    (void)len;
#endif
}

bool usb_link_port_open(void) { return port_open; }

bool usb_link_send(const uint8_t *envelope, size_t len) {
    static uint8_t frame[LINK_MAX_SEND + LINK_MAX_SEND / 254 + 16];
    if (!port_open) return false;
    size_t n = link_frame_encode(envelope, len, frame, sizeof(frame));
    return n && tx_put(frame, n, nullptr, 0);
}

bool usb_link_send_owned(uint8_t *envelope, size_t len) {
    bool ok = false;
    if (port_open && len <= LINK_MAX_ENVELOPE) {
        portENTER_CRITICAL(&tx_lock);
        if (big_head - big_tail < kBigMax) {
            big[big_head++ % kBigMax] = Big{envelope, len, tx_head};
            ok = true;
        }
        portEXIT_CRITICAL(&tx_lock);
    }
    if (!ok) {
        free(envelope);
        return false;
    }
    if (io_task) xTaskNotifyGive(io_task);
    return true;
}

bool usb_link_next(link_rx_t *out) { return inbox && xQueueReceive(inbox, out, 0) == pdTRUE; }

int usb_link_port_event(void) { return port_event.exchange(0); }

uint32_t usb_link_dropped(void) { return dropped + decoder.no_memory + decoder.too_long; }
