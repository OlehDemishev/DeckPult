#!/bin/sh
# Generates the deck's fonts in firmware/src/ui/fonts/:
#   deck_font_<size>.c  Inter SemiBold with Latin-1, the German letters, Ukrainian Cyrillic and some typographic
#                       punctuation: tile labels and page names are user data (DE umlauts, UK letters).
#   deck_num_<size>.c   Inter SemiBold, only what numbers and times are made of, for large values and the pairing code.
#   deck_icon_<size>.c  Phosphor Fill under the code points of LVGL's LV_SYMBOL_* (and some of our own), so the UI code
#                       keeps using LV_SYMBOL_*.
#
# Inputs (npm, installed by `npm ci` in editor/): @fontsource/inter 5.3.2 (OFL-1.1), @phosphor-icons/web 2.1.1 (MIT).
# Tool: lv_font_conv 1.5.3 (npm, MIT, https://github.com/lvgl/lv_font_conv), run through npx.
# Licences of the fonts: see src/ui/fonts/README.md. The editor's symbols.ts holds the same icon table; a test compares.
#
# Usage: firmware/scripts/gen-fonts.sh
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$ROOT/firmware/src/ui/fonts
INTER=$ROOT/editor/node_modules/@fontsource/inter/files
ICONS=$ROOT/editor/node_modules/@phosphor-icons/web/src/fill/Phosphor-Fill.ttf
[ -f "$ICONS" ] || { echo "run npm ci in editor/ first" >&2; exit 1; }

# Basic Latin, Latin-1 (incl. ÄÖÜäöüß), – — ‘ ’ ‚ “ ” „ • … €; ẞ; Ukrainian Cyrillic (А-я, Єє Іі Її Ґґ), №
LATIN=0x20-0x7E,0xA0-0xFF,0x2BC,0x2013,0x2014,0x2018,0x2019,0x201A,0x201C,0x201D,0x201E,0x2022,0x2026,0x20AC
LATIN_EXT=0x1E9E
CYRILLIC=0x404,0x406,0x407,0x410-0x44F,0x454,0x456,0x457,0x490,0x491,0x2116
NUMBERS=0x20,0x25,0x2B-0x3A,0xB0

# Phosphor code point => LVGL symbol (lv_symbol_def.h). Not in LVGL: 0xF023 lock, 0xF186 moon, 0xF030 camera, 0xF0EB light bulb,
# 0xF130 microphone, 0xF131 microphone off, 0xF042 half circle (dark or light).
SYMBOLS="
0xE340=>0xF001 0xE792=>0xF008 0xE2F0=>0xF00B 0xE182=>0xF00C 0xE4F6=>0xF00D 0xE3DA=>0xF011 0xE270=>0xF013
0xE2C2=>0xF015 0xE20C=>0xF019 0xE036=>0xF021 0xE2FA=>0xF023 0xE45C=>0xF026 0xE44C=>0xF027 0xE44A=>0xF028
0xE2CA=>0xF03E 0xE5A4=>0xF048 0xE3D0=>0xF04B 0xE39E=>0xF04C 0xE46C=>0xF04D 0xE5A6=>0xF051 0xE212=>0xF052
0xE138=>0xF053 0xE13A=>0xF054 0xE3D4=>0xF067 0xE32A=>0xF068 0xE220=>0xF06E 0xE224=>0xF070 0xE4E0=>0xF071
0xE422=>0xF074 0xE13C=>0xF077 0xE136=>0xF078 0xE3F6=>0xF079 0xE24A=>0xF07B 0xE4C0=>0xF093 0xE3B8=>0xF095
0xEAE0=>0xF0C4 0xE1CA=>0xF0C5 0xE248=>0xF0C7 0xE218=>0xF0E0 0xE2DE=>0xF0E7 0xE198=>0xF0EA 0xE0CE=>0xF0F3
0xE2D8=>0xF11C 0xEADE=>0xF124 0xE230=>0xF15B 0xE330=>0xF186 0xE4EA=>0xF1EB 0xE956=>0xF287 0xE0DA=>0xF293
0xE4A6=>0xF2ED 0xE3B4=>0xF304 0xE10E=>0xF030 0xE2DC=>0xF0EB 0xE326=>0xF130 0xE328=>0xF131 0xE18C=>0xF042"
SYMBOLS=$(echo $SYMBOLS | tr ' ' ',')

conv() {  # name, size, then the fonts and ranges
    name=$1 size=$2
    shift 2
    # Same options as LVGL's built-in fonts (scripts/built_in_font/built_in_font_gen.py).
    npx --yes lv_font_conv@1.5.3 --no-compress --no-prefilter --bpp 4 --size "$size" "$@" \
        --format lvgl --force-fast-kern-format --lv-font-name "$name" -o "$OUT/$name.c"
    # LVGL >= 9.3: the bitmaps are const, so LVGL may draw them in place, as it does for its built-in fonts.
    # The options line records the paths of this machine; keep only the file names.
    python3 - "$OUT/$name.c" "$INTER" "$(dirname "$ICONS")" "$OUT" <<'EOF'
import sys
path, *dirs = sys.argv[1:]
src = open(path, encoding="utf-8").read()
for d in dirs:
    src = src.replace(d.rstrip("/") + "/", "")
anchor = "    .underline_thickness = 1,\n#endif\n"
if anchor not in src:
    import re
    m = re.search(r"    \.underline_thickness = \d+,\n#endif\n", src)
    assert m, "lv_font_conv output changed: " + path
    anchor = m.group(0)
src = src.replace(anchor, anchor + "#if LV_VERSION_CHECK(9, 3, 0)\n    .static_bitmap = 1,\n#endif\n", 1)
open(path, "w", encoding="utf-8").write(src)
EOF
    echo "wrote $OUT/$name.c"
}

for size in 13 16 20 28; do
    conv deck_font_$size $size --font "$INTER/inter-latin-600-normal.woff" -r "$LATIN" \
        --font "$INTER/inter-latin-ext-600-normal.woff" -r "$LATIN_EXT" \
        --font "$INTER/inter-cyrillic-600-normal.woff" -r "$CYRILLIC"
done
for size in 40 80; do
    conv deck_num_$size $size --font "$INTER/inter-latin-600-normal.woff" -r "$NUMBERS"
done
for size in 16 22 24 34 56; do
    conv deck_icon_$size $size --font "$ICONS" -r "$SYMBOLS"
done
