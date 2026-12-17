#include "hw.h"
#include "hw_private.h"

namespace hw {

esp_err_t board_init() {
#if DECKPULT_EXPANDER_WAVESHARE_MCU
    // Panel power, panel reset and the backlight enable are behind the expander: it comes first.
    HW_TRY(expander_init(), "board: IO expander");
#endif
    HW_TRY(backlight_init(), "board: backlight");
    return ESP_OK;
}

}  // namespace hw
