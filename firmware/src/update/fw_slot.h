// The device's side of a firmware update: the flash slot that is not running, the first start of a new firmware, the restart.
#pragma once

#include "fw_trial.h"
#include "fw_update.h"

// The slot that is not running, for fw_update_init(). capacity 0 if this board's flash has no second slot.
fw_update_io_t fw_slot_io(void);

// First thing in setup(): if this firmware starts for the first time after an update, a watchdog now covers the main task.
void fw_trial_start(void);
void fw_trial_feed(void);  // between the long steps of setup()
// Every loop. Keeps the new firmware or restarts into the old one. Costs nothing once that is decided.
void fw_trial_poll(const fw_health_t &health);
bool fw_trial_running(void);

// Restarts into the slot fw_update chose.
void fw_restart(void);
