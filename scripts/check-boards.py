#!/usr/bin/env python3
"""Check boards/*.json: required fields, value types, known chips and no pin used twice or reserved by the chip."""
import json
import pathlib
import re
import sys

# Pins a profile must not use: flash, PSRAM, native USB, or not bonded out (ESP32-S3 / ESP32-C3 datasheets).
CHIPS = {
    "esp32s3": {"max": 48, "reserved": {*range(22, 33)}, "octal_psram": {*range(33, 38)}, "usb": {19, 20}},
    "esp32c3": {"max": 21, "reserved": {*range(11, 18)}, "octal_psram": set(), "usb": {18, 19}},
}
BUS_PINS = {
    "rgb": {"hsync", "vsync", "de", "pclk", "data"},
    "qspi": {"cs", "sck", "d0", "d1", "d2", "d3"},
    "spi": {"cs", "sck", "mosi", "dc"},
}
TIMING = {"pclk_hz", "hsync_pulse", "hsync_back", "hsync_front", "vsync_pulse", "vsync_back", "vsync_front", "pclk_active_neg"}
TODO = "TODO"


def check(path):
    errors = []
    p = json.loads(path.read_text("utf-8"))

    def get(dotted, kind):
        value = p
        for key in dotted.split("."):
            value = value.get(key) if isinstance(value, dict) else None
        wrong_bool = isinstance(value, bool) and kind is not bool
        if wrong_bool or not isinstance(value, kind):
            names = kind.__name__ if isinstance(kind, type) else "/".join(k.__name__ for k in kind)
            errors.append(f"{dotted}: expected {names}, got {value!r}")
            return None
        return value

    if get("id", str) != path.stem:
        errors.append("id must equal the file name")
    for field in ("name", "display.driver", "touch.driver"):
        get(field, str)
    tier = get("tier", int)
    if tier not in (1, 2):
        errors.append("tier must be 1 or 2")
    if tier == 1 and TODO in path.read_text("utf-8"):
        errors.append("a Tier 1 profile must not contain TODO")
    for field in ("display.width", "display.height", "touch.points", "touch.i2c_hz", "memory.flash_mb", "memory.psram_mb"):
        get(field, int)
    get("display.size_in", (int, float))
    for field in ("usb_hid", "ble", "wifi"):
        get(f"capabilities.{field}", bool)
    for owner in ("touch", "io_expander"):
        if owner in p and not re.fullmatch(r"0x[0-7][0-9A-F]", str(p[owner].get("i2c_address"))):
            errors.append(f"{owner}.i2c_address must look like 0x5D")
    for field, allowed in (("display.shape", {"rect", "round"}), ("screen_class", {"small", "medium", "large"})):
        if get(field, str) not in allowed:
            errors.append(f"{field} must be one of {sorted(allowed)}")
    sources = get("sources", list) or []
    if not sources or not all(isinstance(s, str) and s.startswith("https://") for s in sources):
        errors.append("sources must be a non-empty list of https links")

    bus = p.get("display", {}).get("bus")
    lcd_pins = get("display.pins", dict) or {}
    if bus not in BUS_PINS:
        errors.append(f"display.bus must be one of {sorted(BUS_PINS)}")
    elif missing := BUS_PINS[bus] - lcd_pins.keys():
        errors.append(f"display.pins: missing {sorted(missing)}")
    if bus == "rgb":
        if len(lcd_pins.get("data", [])) != 16:
            errors.append("display.pins.data needs 16 pins")
        if missing := TIMING - (get("display.timing", dict) or {}).keys():
            errors.append(f"display.timing: missing {sorted(missing)}")
    elif bus:
        get("display.spi_hz", int)

    chip = CHIPS.get(p.get("chip"))
    if not chip:
        return errors + [f"unknown chip {p.get('chip')!r}"]
    if p["chip"] == "esp32c3" and p.get("capabilities", {}).get("usb_hid"):
        errors.append("ESP32-C3 has no USB OTG: usb_hid must be false")

    forbidden = chip["reserved"] | chip["usb"]
    if p.get("memory", {}).get("psram_mode") == "octal":
        forbidden |= chip["octal_psram"]
    used = {}
    groups = {
        "display.pins": lcd_pins,
        "touch.pins": get("touch.pins", dict) or {},
        "display.backlight": {"enable": p.get("display", {}).get("backlight", {}).get("enable")},
        "other_pins": p.get("other_pins", {}),
    }
    for group, pins in groups.items():
        for name, value in pins.items():
            for pin in value if isinstance(value, list) else [value]:
                if isinstance(pin, str) and re.fullmatch(r"io_expander:[0-7]", pin) and "io_expander" in p:
                    pass
                elif pin == TODO:
                    continue
                elif not isinstance(pin, int) or isinstance(pin, bool) or not 0 <= pin <= chip["max"]:
                    errors.append(f"{group}.{name}: invalid pin {pin!r}")
                    continue
                elif pin in forbidden:
                    errors.append(f"{group}.{name}: GPIO{pin} is reserved on this board (flash, PSRAM or USB)")
                if pin in used:
                    errors.append(f"{group}.{name}: pin {pin} already used by {used[pin]}")
                used[pin] = f"{group}.{name}"
    return errors


profiles = sorted((pathlib.Path(__file__).resolve().parent.parent / "boards").glob("*.json"))
failures = [f"{path.name}: {error}" for path in profiles for error in check(path)]
if failures or not profiles:
    sys.exit("\n".join(failures) or "no board profiles found")
print(f"boards: {len(profiles)} profiles ok")
