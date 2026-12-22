#include "fw_trial.h"

fw_trial_t fw_trial_decide(fw_trial_clock_t *clock, const fw_health_t *health, uint32_t now_ms) {
    if (!health->display || !health->touch || !health->storage || !health->links) return FW_TRIAL_GO_BACK;
    if (!clock->started) {
        clock->started = true;
        clock->since = now_ms;
    }
    return now_ms - clock->since >= FW_TRIAL_MS ? FW_TRIAL_KEEP : FW_TRIAL_WAIT;
}
