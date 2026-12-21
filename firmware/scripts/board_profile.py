# PlatformIO pre-build script: turns the board profile into firmware constants and picks the drivers to compile.
#
# Reads boards/<custom_board_profile>.json (repo root) for the current env and writes deckpult_board.h into the env's
# build directory:
#   - DECKPULT_* macros: board identity, screen, and which display / touch / backlight / expander driver is used;
#   - C++ constants in namespace deckpult::board: every pin, bus setting and timing the drivers need.
# Every value a driver needs must be present and not "TODO", otherwise the build stops with the profile path and field.
# Only the driver sources this board needs are compiled (SRC_FILTER below); the rest of src/hw and src/vendor is
# skipped.
import json
import os
import re
import sys

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

SCREEN_CLASSES = {"small": "DECK_SCREEN_SMALL", "medium": "DECK_SCREEN_MEDIUM", "large": "DECK_SCREEN_LARGE"}
SHAPES = {"rect": 0, "round": 1}
# display.bus -> (display source, supported display.driver values -> vendored component or None)
DISPLAY_BUSES = {
    "rgb": ("display_rgb.cpp", {"none": None}),
    "qspi": ("display_spi.cpp", {"st77922": "esp_lcd_st77922"}),
    "spi": ("display_spi.cpp", {"gc9a01": "esp_lcd_gc9a01"}),
}
# display.init -> source file with that init table
PANEL_INITS = {"st77922_es3c35p": "panel_init_st77922_es3c35p.c"}
TOUCH_DRIVERS = {"gt911": "touch_gt911.cpp", "cst816s": "touch_cst816s.cpp", "st77922": "touch_st77922.cpp"}
EXPANDERS = {"waveshare_mcu": "expander_waveshare_mcu.cpp"}
BACKLIGHT_PWM = {"ledc": "backlight_ledc.cpp", "io_expander": "backlight_expander.cpp"}
EXPANDER_PIN = re.compile(r"io_expander:([0-7])")


def fail(message):
    sys.stderr.write("board_profile.py: error: %s\n" % message)
    env.Exit(1)  # noqa: F821


def c_string(value):
    return '"%s"' % value.replace("\\", "\\\\").replace('"', '\\"')


def get(path, default=KeyError):
    """Value at a dotted path; fails the build if it is missing (unless a default is given) or is "TODO"."""
    value = profile
    for key in path.split("."):
        if not isinstance(value, dict) or key not in value:
            if default is KeyError:
                fail("%s: missing '%s' (needed by the firmware for this board)" % (profile_path, path))
            return default
        value = value[key]
    if value == "TODO" or (isinstance(value, list) and "TODO" in value):
        fail("%s: '%s' is TODO; the firmware needs a sourced value here" % (profile_path, path))
    return value


def need(path, check, what, default=KeyError):
    value = get(path, default)
    if not check(value):
        fail("%s: '%s' must be %s, got %r" % (profile_path, path, what, value))
    return value


is_int = lambda v: isinstance(v, int) and not isinstance(v, bool)  # noqa: E731
is_pos_int = lambda v: is_int(v) and v > 0  # noqa: E731
is_bool = lambda v: isinstance(v, bool)  # noqa: E731
is_gpio = lambda v: is_int(v) and 0 <= v <= 48  # noqa: E731
is_hex_byte = lambda v: isinstance(v, str) and re.fullmatch(r"0x[0-9A-Fa-f]{1,2}", v) is not None  # noqa: E731


def gpio(path):
    return need(path, is_gpio, "a GPIO number")


def pin(path):
    """A GPIO number or "io_expander:<bit>"; returns (gpio or -1, expander bit or -1)."""
    value = get(path)
    if is_gpio(value):
        return value, -1
    match = EXPANDER_PIN.fullmatch(value) if isinstance(value, str) else None
    if not match:
        fail("%s: '%s' must be a GPIO number or \"io_expander:<bit>\", got %r" % (profile_path, path, value))
    return -1, int(match.group(1))


def choice(path, options):
    return need(path, lambda v: v in options, "one of %s" % sorted(options))


project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
repo_dir = os.path.dirname(project_dir)
board_id = env.GetProjectOption("custom_board_profile", "")  # noqa: F821
if not board_id:
    fail("env '%s' has no custom_board_profile" % env.subst("$PIOENV"))  # noqa: F821

profile_path = os.path.join(repo_dir, "boards", board_id + ".json")
if not os.path.isfile(profile_path):
    fail("board profile not found: %s" % profile_path)
with open(profile_path, encoding="utf-8") as f:
    profile = json.load(f)

# --- Identity, screen, capabilities -----------------------------------------------------------------------------------
need("id", lambda v: v == board_id, "the file name '%s'" % board_id)
name = need("name", lambda v: isinstance(v, str), "a string")
chip = need("chip", lambda v: isinstance(v, str), "a string")
mcu = env.BoardConfig().get("build.mcu", "")  # noqa: F821
if mcu != chip:
    fail("%s: chip is '%s' but env '%s' builds for '%s'"
         % (profile_path, chip, env.subst("$PIOENV"), mcu))  # noqa: F821
psram_mb = need("memory.psram_mb", lambda v: is_int(v) and v >= 0, "a number >= 0")
width = need("display.width", is_pos_int, "a positive integer")
height = need("display.height", is_pos_int, "a positive integer")
shape = choice("display.shape", SHAPES)
screen_class = choice("screen_class", SCREEN_CLASSES)
usb_hid = need("capabilities.usb_hid", is_bool, "true or false")
ble = need("capabilities.ble", is_bool, "true or false")
wifi = need("capabilities.wifi", is_bool, "true or false")
touch_points = need("touch.points", lambda v: is_int(v) and v >= 0, "a number >= 0")
# USB HID needs USB OTG (TinyUSB device); BLE HID needs a chip with Bluetooth LE (docs/BOARDS.md).
if usb_hid and chip not in ("esp32s2", "esp32s3", "esp32p4"):
    fail("%s: capabilities.usb_hid is true but %s has no USB OTG" % (profile_path, chip))
if ble and chip in ("esp32s2", "esp32p4"):
    fail("%s: capabilities.ble is true but %s has no Bluetooth LE radio" % (profile_path, chip))

defines = []    # (name, value) -> #define, usable from C and #if
constants = []  # (type, name, value) -> constexpr in namespace deckpult::board
# always compiled from src/hw
sources = ["hw_logic.c", "log.cpp", "board.cpp", "touch.cpp", "i2c_bus.cpp", "links.cpp", "usb_link.cpp"]
if usb_hid:
    sources.append("usb_hid.cpp")
if ble:
    sources.append("ble_hid.c")
if wifi:
    sources.append("wifi_link.cpp")
vendor = []


def const(ctype, cname, value):
    if isinstance(value, bool):
        value = "true" if value else "false"
    constants.append((ctype, cname, value))


# --- Display ----------------------------------------------------------------------------------------------------------
bus = choice("display.bus", DISPLAY_BUSES)
display_source, drivers = DISPLAY_BUSES[bus]
driver = choice("display.driver", drivers)
sources.append(display_source)
if drivers[driver]:
    vendor.append(drivers[driver])
defines.append(("DECKPULT_DISPLAY_BUS_" + bus.upper(), 1))
if driver != "none":
    defines.append(("DECKPULT_LCD_" + driver.upper(), 1))

if bus == "rgb":
    if psram_mb <= 0:
        fail("%s: an RGB panel needs PSRAM for its frame buffers (memory.psram_mb is 0)" % profile_path)
    for p in ("hsync", "vsync", "de", "pclk"):
        const("int", "kRgb" + p.capitalize(), gpio("display.pins." + p))
    data = need("display.pins.data", lambda v: isinstance(v, list) and len(v) == 16 and all(map(is_gpio, v)),
                "a list of 16 GPIO numbers")
    const("int", "kRgbData[16]", "{%s}" % ", ".join(map(str, data)))
    const("uint32_t", "kRgbPclkHz", need("display.timing.pclk_hz", is_pos_int, "a positive integer"))
    for t in ("hsync_pulse", "hsync_back", "hsync_front", "vsync_pulse", "vsync_back", "vsync_front"):
        camel = "".join(w.capitalize() for w in t.split("_"))
        const("uint32_t", "kRgb" + camel, need("display.timing." + t, is_pos_int, "a positive integer"))
    const("bool", "kRgbPclkActiveNeg", need("display.timing.pclk_active_neg", is_bool, "true or false"))
else:
    const("int", "kLcdCs", gpio("display.pins.cs"))
    const("int", "kLcdSck", gpio("display.pins.sck"))
    if bus == "qspi":
        for i in range(4):
            const("int", "kLcdD%d" % i, gpio("display.pins.d%d" % i))
    else:
        const("int", "kLcdMosi", gpio("display.pins.mosi"))
        const("int", "kLcdDc", gpio("display.pins.dc"))
    rst = get("display.pins.rst", None)
    const("int", "kLcdRst", gpio("display.pins.rst") if rst is not None else -1)  # absent: software reset only
    te = get("display.pins.te", None)
    const("int", "kLcdTe", gpio("display.pins.te") if te is not None else -1)  # absent: no hardware VSync/TE
    const("uint32_t", "kLcdSpiHz", need("display.spi_hz", is_pos_int, "a positive integer"))
    const("int", "kLcdSpiMode", need("display.spi_mode", lambda v: v in (0, 1, 2, 3), "0..3"))
    const("bool", "kLcdBgr", choice("display.color_order", {"rgb", "bgr"}) == "bgr")
    const("bool", "kLcdInvertColor", need("display.invert_color", is_bool, "true or false"))
    const("bool", "kLcdMirrorX", need("display.mirror_x", is_bool, "true or false"))
    const("bool", "kLcdMirrorY", need("display.mirror_y", is_bool, "true or false"))
    # LVGL renders byte-swapped RGB565 when the panel expects the high byte first (macro: picks the colour format).
    defines.append(("DECKPULT_LCD_SWAP_BYTES", int(need("display.swap_bytes", is_bool, "true or false"))))
    x_align = need("display.x_align", is_pos_int, "a positive integer", default=1)
    if width % x_align:
        fail("%s: display.width %d is not a multiple of display.x_align %d" % (profile_path, width, x_align))
    const("int", "kLcdXAlign", x_align)
    init = get("display.init", None)
    if init is not None:
        if init not in PANEL_INITS:
            fail("%s: display.init '%s' is not in the firmware (known: %s)" % (profile_path, init, sorted(PANEL_INITS)))
        sources.append(PANEL_INITS[init])
        defines.append(("DECKPULT_LCD_INIT_" + init.upper(), 1))

# --- IO expander ------------------------------------------------------------------------------------------------------
expander = get("io_expander", None)
if expander is not None:
    exp_driver = choice("io_expander.driver", EXPANDERS)
    sources.append(EXPANDERS[exp_driver])
    defines.append(("DECKPULT_EXPANDER_" + exp_driver.upper(), 1))
    exp_address = int(need("io_expander.i2c_address", is_hex_byte, "a hex byte"), 16)
    const("uint8_t", "kExpanderI2cAddress", "0x%02X" % exp_address)
    exp_pins = need("io_expander.pins", lambda v: isinstance(v, dict) and v, "an object of named bits")
    for pname, bit in exp_pins.items():
        if not (is_int(bit) and 0 <= bit <= 7):
            fail("%s: io_expander.pins.%s must be a bit number 0..7, got %r" % (profile_path, pname, bit))
    output_mask = sum(1 << b for b in exp_pins.values())
    # The pin named usb_can_select routes the native USB lines to the CAN transceiver when high: it must stay low.
    forbidden = 1 << exp_pins["usb_can_select"] if "usb_can_select" in exp_pins else 0
    initial = int(need("io_expander.initial_output", is_hex_byte, "a hex byte"), 16)
    if initial & forbidden:
        fail("%s: io_expander.initial_output 0x%02X sets usb_can_select (bit %d): USB would be routed to CAN"
             % (profile_path, initial, exp_pins["usb_can_select"]))
    const("uint8_t", "kExpanderInitialOutput", "0x%02X" % initial)
    const("uint8_t", "kExpanderOutputMask", "0x%02X" % output_mask)
    const("uint8_t", "kExpanderForbiddenHigh", "0x%02X" % forbidden)


def pin_const(prefix, path):
    io, bit = pin(path)
    if bit >= 0 and expander is None:
        fail("%s: '%s' is behind an IO expander but the profile has no io_expander" % (profile_path, path))
    const("int", prefix + "Gpio", io)
    const("int", prefix + "ExpanderBit", bit)


# --- Backlight --------------------------------------------------------------------------------------------------------
pwm = choice("display.backlight.pwm", BACKLIGHT_PWM)
sources.append(BACKLIGHT_PWM[pwm])
defines.append(("DECKPULT_BACKLIGHT_" + ("LEDC" if pwm == "ledc" else "EXPANDER"), 1))
pin_const("kBacklight", "display.backlight.enable")
if pwm == "ledc" and pin("display.backlight.enable")[0] < 0:
    fail("%s: LEDC backlight needs a GPIO in display.backlight.enable" % profile_path)
if pwm == "io_expander" and expander is None:
    fail("%s: backlight pwm is io_expander but the profile has no io_expander" % profile_path)
const("bool", "kBacklightActiveHigh", need("display.backlight.active_high", is_bool, "true or false"))
const("bool", "kBacklightPwmInverted", need("display.backlight.pwm_inverted", is_bool, "true or false", default=False))

# --- Touch ------------------------------------------------------------------------------------------------------------
touch = choice("touch.driver", TOUCH_DRIVERS)
choice("touch.bus", {"i2c"})
sources.append(TOUCH_DRIVERS[touch])
defines.append(("DECKPULT_TOUCH_" + touch.upper(), 1))
const("uint8_t", "kTouchI2cAddress", "0x%02X" % int(need("touch.i2c_address", is_hex_byte, "a hex byte"), 16))
const("uint32_t", "kI2cHz", need("touch.i2c_hz", is_pos_int, "a positive integer"))
const("int", "kI2cSda", gpio("touch.pins.sda"))
const("int", "kI2cScl", gpio("touch.pins.scl"))
const("int", "kTouchIrq", gpio("touch.pins.irq"))
pin_const("kTouchRst", "touch.pins.rst")
const("int", "kTouchPoints", need("touch.points", lambda v: is_int(v) and 1 <= v <= 10, "1..10"))
const("bool", "kTouchSwapXY", need("touch.swap_xy", is_bool, "true or false"))
const("bool", "kTouchMirrorX", need("touch.mirror_x", is_bool, "true or false"))
const("bool", "kTouchMirrorY", need("touch.mirror_y", is_bool, "true or false"))

# --- UI strings -------------------------------------------------------------------------------------------------------
# i18n/ by default; DECKPULT_I18N_DIR builds against another catalog (e.g. one still under review).
i18n_dir = os.environ.get("DECKPULT_I18N_DIR") or os.path.join(repo_dir, "i18n")
with open(os.path.join(i18n_dir, "en.json"), encoding="utf-8") as f:
    app_name = json.load(f)["app.name"]
sys.path.insert(0, os.path.join(project_dir, "scripts"))
import gen_strings  # noqa: E402

gen_dir = os.path.join(env.subst("$BUILD_DIR"), "generated")  # noqa: F821
error = gen_strings.generate(i18n_dir, os.path.join(gen_dir, "deck_strings.h"))
if error:
    fail(error)

# --- Header -----------------------------------------------------------------------------------------------------------
lines = [
    "// Generated by firmware/scripts/board_profile.py from boards/%s.json. Do not edit." % board_id,
    "#pragma once",
    "#define DECKPULT_BOARD_ID %s" % c_string(board_id),
    "#define DECKPULT_BOARD_NAME %s" % c_string(name),
    "#define DECKPULT_SCREEN_WIDTH %d" % width,
    "#define DECKPULT_SCREEN_HEIGHT %d" % height,
    "#define DECKPULT_SCREEN_ROUND %d" % SHAPES[shape],
    "#define DECKPULT_SCREEN_CLASS %s" % SCREEN_CLASSES[screen_class],
    "#define DECKPULT_USB_HID %d" % int(usb_hid),
    "#define DECKPULT_BLE %d" % int(ble),
    "#define DECKPULT_WIFI %d" % int(wifi),
    "#define DECKPULT_PSRAM %d  // memory.psram_mb > 0" % int(psram_mb > 0),
    "#define DECKPULT_TOUCH_POINTS %d" % touch_points,
    '// From i18n/en.json "app.name" (the product name, not translated).',
    "#define DECKPULT_APP_NAME %s" % c_string(app_name),
    "// Drivers for this board",
]
lines += ["#define %s %s" % d for d in defines]
lines += ["", "#ifdef __cplusplus", "#include <stdint.h>", "namespace deckpult::board {"]
lines += ["inline constexpr %s %s = %s;" % c for c in constants]
lines += ["}  // namespace deckpult::board", "#endif", ""]
header = "\n".join(lines)

os.makedirs(gen_dir, exist_ok=True)
header_path = os.path.join(gen_dir, "deckpult_board.h")
old = open(header_path, encoding="utf-8").read() if os.path.exists(header_path) else None
if old != header:  # rewrite only on change so unchanged builds stay incremental
    with open(header_path, "w", encoding="utf-8") as f:
        f.write(header)
env.Append(CPPPATH=[gen_dir])  # noqa: F821
# deck_ui.c: compile the layout of this screen class only, so only its fonts are linked.
env.Append(CPPDEFINES=["DECK_UI_ONLY_" + screen_class.upper()])  # noqa: F821

# --- Sources: only this board's drivers -------------------------------------------------------------------------------
src_filter = ["+<*>", "-<hw/>", "-<vendor/>"] + ["+<hw/%s>" % s for s in sorted(set(sources))]
for component in vendor:
    comp_dir = os.path.join(project_dir, "src", "vendor", component)
    with open(os.path.join(comp_dir, "idf_component.yml"), encoding="utf-8") as f:
        version = re.search(r"^version:\s*\"?(\d+)\.(\d+)\.(\d+)", f.read(), re.M)
    src_filter.append("+<vendor/%s/>" % component)
    env.Append(CPPPATH=[os.path.join(comp_dir, d) for d in ("include", "priv_include")  # noqa: F821
                        if os.path.isdir(os.path.join(comp_dir, d))])
    # What the component's CMake (cu_pkg_define_version) would define.
    macro = component.upper()
    env.Append(CPPDEFINES=[(macro + "_VER_" + part, version.group(i + 1))  # noqa: F821
                           for i, part in enumerate(("MAJOR", "MINOR", "PATCH"))])
env.Replace(SRC_FILTER=src_filter)  # noqa: F821

print("DeckPult board profile: %s (%dx%d %s, %s, usb_hid=%s, ble=%s); display %s/%s, touch %s, backlight %s%s"
      % (board_id, width, height, shape, screen_class, usb_hid, ble, bus, driver, touch, pwm,
         ", expander " + expander["driver"] if expander else ""))
