#!/usr/bin/env bash
# Builds what the app writes to a new board (D-043): for each board one image with bootloader, partition table and
# firmware, and boards.json, which the app reads.
#
#   scripts/build-board-images.sh <version> <folder>
#
# These are not signed: the app that brings them is, and boards.json holds their SHA-256. Nothing is flashed or published.
set -euo pipefail
fail() { echo "error: $*" >&2; exit 1; }
VERSION=${1:-} OUT=${2:-}
[[ $VERSION =~ ^[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}$ && -n $OUT ]] || fail "usage: $0 <version, such as 1.0.0> <folder>"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
cd "$(dirname "$0")/.."
# Messages of the Arduino core name its source files: without the builder's home folder.
export PLATFORMIO_BUILD_FLAGS="-D DECKPULT_FIRMWARE_NUMBER='\"$VERSION\"' -ffile-prefix-map=$HOME/=/"
pio run -s -d firmware -e waveshare-7b -e es3c35p -e esp32-2424s012
python3 - "$OUT" <<'PY'
import hashlib, json, pathlib, re, sys
out = pathlib.Path(sys.argv[1])
ini = pathlib.Path("firmware/platformio.ini").read_text("utf-8")
boards = []
for env in ("waveshare-7b", "es3c35p", "esp32-2424s012"):
    section = ini.split(f"[env:{env}]")[1].split("\n[")[0]
    board = re.search(r"custom_board_profile = (\S+)", section)[1]
    profile = json.loads(pathlib.Path(f"boards/{board}.json").read_text("utf-8"))
    build = pathlib.Path(f"firmware/.pio/build/{env}")
    image = (build / "firmware.factory.bin").read_bytes()
    # The app writes it to address 0: it must hold the partition table and the firmware where the chip looks for them.
    for part, at in (("partitions.bin", 0x8000), ("firmware.bin", 0x10000)):
        data = (build / part).read_bytes()
        if image[at:at + len(data)] != data:
            sys.exit(f"error: {env}: {part} is not at {at:#x} of the image")
    if image[0] != 0xE9:
        sys.exit(f"error: {env}: no bootloader at the start of the image")
    (out / f"{board}.bin").write_bytes(image)
    boards.append({"id": board, "name": profile["name"], "chip": profile["chip"], "flash_mb": profile["memory"]["flash_mb"],
                   "file": f"{board}.bin", "sha256": hashlib.sha256(image).hexdigest()})
(out / "boards.json").write_text(json.dumps(boards, indent=2) + "\n", "utf-8")
PY
