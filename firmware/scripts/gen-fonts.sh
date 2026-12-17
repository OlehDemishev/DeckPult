#!/bin/sh
# Generates firmware/src/ui/fonts/deck_font_<size>.c: Montserrat Medium with Latin-1, the German letters, Ukrainian
# Cyrillic and some typographic punctuation, plus LVGL's built-in symbols (LV_SYMBOL_*) from Font Awesome 5 Free.
# LVGL's own Montserrat fonts carry ASCII only, but tile labels and page names are user data (DE umlauts, UK letters).
#
# Inputs (not kept in the repo), the same files LVGL's built-in fonts are made from,
# https://github.com/lvgl/lvgl/tree/v8.3.11/scripts/built_in_font :
#   Montserrat-Medium.ttf                    sha256 421f26b23e2be6b98373d32acd3cb2897b154d4bf0a77d26534ce476e4cbed53
#   FontAwesome5-Solid+Brands+Regular.woff   sha256 f4e42f6cd69e5dbdcccc0f2f5be136cebde0e427641e45403bf9173a92da95f4
# Tool: lv_font_conv 1.5.3 (npm, MIT, https://github.com/lvgl/lv_font_conv), run through npx.
# Licences of the fonts: see src/ui/fonts/README.md.
#
# Usage: firmware/scripts/gen-fonts.sh <directory with the two input files>
set -eu

IN=${1:?usage: gen-fonts.sh <directory with Montserrat-Medium.ttf and FontAwesome5-Solid+Brands+Regular.woff>}
OUT=$(cd "$(dirname "$0")/../src/ui/fonts" && pwd)
SIZES="14 16 20 28"

# Basic Latin, Latin-1 (incl. ÄÖÜäöüß), ẞ, Ukrainian Cyrillic (А-я, Єє Іі Її Ґґ, ʼ), – — ‘ ’ ‚ “ ” „ • … € №
TEXT=0x20-0x7E,0xA0-0xFF,0x1E9E,0x2BC,0x404,0x406,0x407,0x410-0x44F,0x454,0x456,0x457,0x490,0x491
TEXT=$TEXT,0x2013,0x2014,0x2018,0x2019,0x201A,0x201C,0x201D,0x201E,0x2022,0x2026,0x20AC,0x2116
# Every LV_SYMBOL_* of LVGL 9.6 (lv_symbol_def.h) except the bullet, which comes from Montserrat.
SYMBOLS=0xF001,0xF008,0xF00B,0xF00C,0xF00D,0xF011,0xF013,0xF015,0xF019,0xF01C,0xF021,0xF026,0xF027,0xF028,0xF03E
SYMBOLS=$SYMBOLS,0xF043,0xF048,0xF04B,0xF04C,0xF04D,0xF051,0xF052,0xF053,0xF054,0xF067,0xF068,0xF06E,0xF070,0xF071
SYMBOLS=$SYMBOLS,0xF074,0xF077,0xF078,0xF079,0xF07B,0xF093,0xF095,0xF0C4,0xF0C5,0xF0C7,0xF0C9,0xF0E0,0xF0E7,0xF0EA
SYMBOLS=$SYMBOLS,0xF0F3,0xF11C,0xF124,0xF158,0xF1EB,0xF240,0xF241,0xF242,0xF243,0xF244,0xF287,0xF293,0xF2ED,0xF304
SYMBOLS=$SYMBOLS,0xF55A,0xF7C2,0xF8A2

for size in $SIZES; do
    name=deck_font_$size
    # Same options as LVGL's built-in fonts (scripts/built_in_font/built_in_font_gen.py).
    npx --yes lv_font_conv@1.5.3 --no-compress --no-prefilter --bpp 4 --size "$size" \
        --font "$IN/Montserrat-Medium.ttf" -r "$TEXT" \
        --font "$IN/FontAwesome5-Solid+Brands+Regular.woff" -r "$SYMBOLS" \
        --format lvgl --force-fast-kern-format --lv-font-name "$name" -o "$OUT/$name.c"
    # LVGL >= 9.3: the bitmaps are const, so LVGL may draw them in place, as it does for its built-in fonts.
    # The options line records the paths of this machine; keep only the file names.
    python3 - "$OUT/$name.c" "$IN" "$OUT" <<'EOF'
import sys
path, in_dir, out_dir = sys.argv[1:]
src = open(path, encoding="utf-8").read()
for d in (in_dir, out_dir):
    src = src.replace(d.rstrip("/") + "/", "")
anchor = "    .underline_thickness = 1,\n#endif\n"
assert anchor in src, "lv_font_conv output changed: " + path
src = src.replace(anchor, anchor + "#if LV_VERSION_CHECK(9, 3, 0)\n    .static_bitmap = 1,\n#endif\n", 1)
open(path, "w", encoding="utf-8").write(src)
EOF
    echo "wrote $OUT/$name.c"
done
