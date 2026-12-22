#include "fw_slot.h"

#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>

#include "hw/log.h"

// The Arduino core would keep every new firmware before setup() has run (esp32-hal-misc.c). Later: fw_trial_poll().
extern "C" bool verifyRollbackLater() { return true; }

namespace {

const esp_partition_t *slot;
esp_ota_handle_t handle;
bool open;

void slot_abandon(void *) {
    if (open) esp_ota_abort(handle);
    open = false;
}

bool slot_begin(void *ctx, uint32_t) {
    slot_abandon(ctx);
    // Erases piece by piece while it writes, so no message waits for seconds. Refused by ESP-IDF while this firmware is
    // itself still on trial: the slot then holds the one to go back to.
    esp_err_t err = esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (err != ESP_OK) deck_log("update: cannot prepare the slot: %s", esp_err_to_name(err));
    open = err == ESP_OK;
    return open;
}

bool slot_write(void *, uint32_t, const uint8_t *data, size_t len) {
    esp_err_t err = esp_ota_write(handle, data, len);
    if (err != ESP_OK) deck_log("update: writing failed: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

bool slot_read(void *, uint32_t offset, uint8_t *out, size_t len) {
    return esp_partition_read(slot, offset, out, len) == ESP_OK;
}

bool slot_activate(void *) {
    open = false;
    esp_err_t err = esp_ota_end(handle);  // also checks that it is an image for this chip
    if (err == ESP_OK) err = esp_ota_set_boot_partition(slot);
    if (err != ESP_OK) deck_log("update: the image cannot be started: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

bool on_trial;
fw_trial_clock_t trial_clock;

// The core's task watchdog restarts the chip (CONFIG_ESP_TASK_WDT_PANIC), and a restart during the trial means going back.
// Some single steps on flash can come close to its usual 5 s, so a trial gives them more.
void watchdog(uint32_t timeout_ms) {
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
    const uint32_t idle = 1;
#else
    const uint32_t idle = 0;
#endif
    const esp_task_wdt_config_t config = {.timeout_ms = timeout_ms, .idle_core_mask = idle, .trigger_panic = true};
    esp_err_t err = esp_task_wdt_reconfigure(&config);
    if (err != ESP_OK) deck_log("update: watchdog: %s", esp_err_to_name(err));
}

}  // namespace

fw_update_io_t fw_slot_io(void) {
    slot = esp_ota_get_next_update_partition(nullptr);
    if (slot == esp_ota_get_running_partition()) slot = nullptr;
    return {nullptr, slot ? slot->size : 0, slot_begin, slot_write, slot_read, slot_activate, slot_abandon};
}

void fw_trial_start(void) {
    esp_ota_img_states_t state;
    on_trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
               state == ESP_OTA_IMG_PENDING_VERIFY;
    if (!on_trial) return;
    watchdog(15000);
    esp_task_wdt_add(nullptr);
}

void fw_trial_feed(void) {
    if (on_trial) esp_task_wdt_reset();
}

bool fw_trial_running(void) { return on_trial; }

void fw_trial_poll(const fw_health_t &health) {
    if (!on_trial) return;
    esp_task_wdt_reset();
    if (!trial_clock.started) deck_log("update: first start of this firmware; it is kept after %d s", FW_TRIAL_MS / 1000);
    switch (fw_trial_decide(&trial_clock, &health, millis())) {
        case FW_TRIAL_WAIT: return;
        case FW_TRIAL_KEEP: {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            if (err != ESP_OK) {
                deck_log("update: cannot keep this firmware: %s; trying again", esp_err_to_name(err));
                trial_clock.started = false;
                return;
            }
            deck_log("update: this firmware stays");
            break;
        }
        case FW_TRIAL_GO_BACK:
            deck_log("update: display %d, touch %d, storage %d, links %d: back to the firmware before", health.display,
                     health.touch, health.storage, health.links);
            delay(200);  // the log line
            esp_ota_mark_app_invalid_rollback_and_reboot();  // returns only if there is nothing to go back to
            deck_log("update: there is no other firmware to go back to; this one stays");
            esp_ota_mark_app_valid_cancel_rollback();
            break;
    }
    on_trial = false;
    esp_task_wdt_delete(nullptr);
    watchdog(CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000);
}

void fw_restart(void) {
    delay(300);  // the answer to the app and the log line leave through the USB task
    ESP.restart();
}
