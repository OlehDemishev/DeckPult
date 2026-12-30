#include <Arduino.h>
#include <esp_intr_alloc.h>

#include "hw.h"
#include "hw_private.h"
#include "perf/perf.h"

namespace hw {

esp_err_t board_init() {
#if DECKPULT_EXPANDER_WAVESHARE_MCU
    // Panel power, panel reset and the backlight enable are behind the expander: it comes first.
    HW_TRY(expander_init(), "board: IO expander");
#endif
    HW_TRY(backlight_init(), "board: backlight");
    return ESP_OK;
}

void board_poll() {
#if DECKPULT_EXPANDER_WAVESHARE_MCU
#if DECKPULT_PERF
    static bool tested;
    if (!tested && millis() > 3000) {  // before the script's first swipe
        tested = true;
        expander_self_test();
        esp_intr_dump(stdout);  // are the panel and the copy DMA on one interrupt level?
    }
#endif
    expander_poll();
#endif
}

}  // namespace hw
