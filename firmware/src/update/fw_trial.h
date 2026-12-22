// The first start of an updated firmware (docs/FIRMWARE-UPDATE.md, "When something goes wrong"): keep it, or go back to the one
// before? Pure decision; fw_slot.cpp carries it out. Until it is kept, any reset makes the bootloader go back.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW_TRIAL_MS 20000  // the main loop has to run this long

typedef struct {
    bool display, touch, storage, links;  // started without an error
} fw_health_t;

typedef enum { FW_TRIAL_WAIT, FW_TRIAL_KEEP, FW_TRIAL_GO_BACK } fw_trial_t;

typedef struct {
    bool started;  // the first call was made
    uint32_t since;
} fw_trial_clock_t;

// Asked from every loop with the current time (it may wrap around). A part that failed to start does not start later, so that
// is decided at once.
fw_trial_t fw_trial_decide(fw_trial_clock_t *clock, const fw_health_t *health, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
