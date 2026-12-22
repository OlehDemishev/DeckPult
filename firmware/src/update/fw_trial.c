#include "fw_trial.h"

fw_trial_t fw_trial_decide(const fw_health_t *health, uint32_t loop_running_ms) {
    if (!health->display || !health->touch || !health->storage || !health->links) return FW_TRIAL_GO_BACK;
    return loop_running_ms >= FW_TRIAL_MS ? FW_TRIAL_KEEP : FW_TRIAL_WAIT;
}
