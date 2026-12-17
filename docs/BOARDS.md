# Boards

## Support tiers
- **Tier 1 — official.** On the owner's desk, every hardware gate is checked on them.
- **Tier 2 — community.** Profile submitted by a user via PR, tested by its author, CI builds it.
- **Tier 3 — custom.** "Custom board" mode in the web flasher: the user picks display driver, touch driver and pins.

## Tier 1 boards

| Board | Chip | Display | Bus | Driver | Touch | Shape | USB HID | Notes |
|---|---|---|---|---|---|---|---|---|
| Waveshare ESP32-S3-Touch-LCD-7B | ESP32-S3 N16R8 | 7", 1024×600 | RGB | (see vendor wiki) | GT911, 5-point | rect | ✅ | Touch reset via IO expander (EXIO1) |
| LCDWIKI ES3C35P | ESP32-S3 N16R8 | 3.5" IPS, 320×480 | QSPI | ST77922 | capacitive, I2C | rect | ✅ | Mic, speaker, TF, RGB LED, battery charger on board |
| ESP32-2424S012 | ESP32-C3 | 1.28", 240×240 | SPI | GC9A01 | CST816D, **single-touch** | round | ❌ | HID over BLE only; no PSRAM — watch memory (risk R2) |

Sources:
- 7B: https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-7B , https://docs.waveshare.com/ESP32-S3-Touch-LCD-7B
- ES3C35P: https://www.lcdwiki.com/3.5inch_ESP32-S3_Display
- ST77922 driver: https://components.espressif.com/components/espressif/esp_lcd_st77922
- ESP32-2424S012: vendor documentation (to be linked in Phase 1)

## Capabilities by chip

| Chip | USB HID | BLE | Wi-Fi | Notes |
|---|---|---|---|---|
| ESP32-S3 | ✅ | ✅ (LE only) | ✅ | full feature set |
| ESP32-S2 | ✅ | ❌ | ✅ | USB + Wi-Fi only |
| ESP32-C3 / C6 | ❌ | ✅ | ✅ | HID over BLE; USB for data |
| ESP32 (classic) | ❌ | ✅ | ✅ | HID over BLE; USB via UART bridge for data; e.g. "CYD" boards |
| ESP32-P4 | ✅ | via companion chip (e.g. C6, esp-hosted) | via companion | later; extra risk test for BLE HID through the companion |

## Screen classes (automatic UI layout)
- **Large** (≥ 4"): grid, default 5×3 on 1024×600.
- **Medium** (2–4"): grid, default 3×2 or 4×3 depending on resolution.
- **Small / round** (< 2"): carousel / ring / widget mode (setting). Default: ring for round, carousel for rectangular.

## Profile format (draft — finalized in Phase 1)
`boards/<vendor>-<model>.json` — see the Tier 1 files. Rules:
- Every value must have a source in `sources`. Unknown values stay `"TODO"` — never guess pins or init sequences.
- `capabilities` drives graceful degradation (USB HID, BLE, Wi-Fi, PSRAM, multitouch points).
- A profile may describe a **display family** (controller + bus + resolution) shared by several clones.
