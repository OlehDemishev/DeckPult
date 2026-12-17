# firmware/
PlatformIO + Arduino core 3.x + LVGL + esp_lcd / esp_lcd_touch. Owner: Opus.
Layout (planned): `src/board/` (profile loader, display/touch init), `src/ui/` (grid, ring, carousel, widgets),
`src/transport/` (usb, ble, wifi), `src/hid/`, `src/store/` (layout + settings in flash), `src/proto/` (nanopb, generated).
`platformio.ini` is a draft — verify in Phase 0.
