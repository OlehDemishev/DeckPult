#!/usr/bin/env bash
# Builds the firmware and makes the update files the app sends to decks (docs/FIRMWARE-UPDATE.md):
#
#   scripts/build-firmware.sh <version> <folder>          all boards, signed with the release key: DECKPULT_FIRMWARE_KEY is the
#                                                         name of the keychain item that holds it
#   scripts/build-firmware.sh --dev <version> <folder>    es3c35p only, <version>-dev, signed with this computer's test key
#
# <folder>/<board>.dpfw. Nothing is flashed or published.
set -euo pipefail
fail() { echo "error: $*" >&2; exit 1; }
DEV=
[[ ${1:-} != --dev ]] || { DEV=1; shift; }
VERSION=${1:-} OUT=${2:-}
[[ $VERSION =~ ^[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}$ && -n $OUT ]] || fail "usage: $0 [--dev] <version, such as 1.0.0> <folder>"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
cd "$(dirname "$0")/.."
if [[ -n $DEV ]]; then
  scripts/firmware-dev-key.sh
  ENVS=(es3c35p-dev) SUFFIX=-dev KEYS=firmware/.dev-key/fw_dev_key.h KEY=(--key-file firmware/.dev-key/dev.pem)
else
  [[ -n ${DECKPULT_FIRMWARE_KEY:-} ]] || fail "DECKPULT_FIRMWARE_KEY must name the keychain item with the release key"
  ENVS=(waveshare-7b es3c35p esp32-2424s012) SUFFIX= KEYS=firmware/src/update/fw_keys.h KEY=(--keychain-item "$DECKPULT_FIRMWARE_KEY")
fi
# Messages of the Arduino core name its source files: without the builder's home folder.
export PLATFORMIO_BUILD_FLAGS="-D DECKPULT_FIRMWARE_NUMBER='\"$VERSION\"' -ffile-prefix-map=$HOME/=/"
for env in "${ENVS[@]}"; do
  board=$(awk -v env="[env:${env%-dev}]" '$0 == env { found = 1 } found && /custom_board_profile/ { print $3; exit }' firmware/platformio.ini)
  pio run -s -d firmware -e "$env"
  python3 scripts/sign-firmware.py --board "$board" --version "$VERSION$SUFFIX" --image "firmware/.pio/build/$env/firmware.bin" \
    --public-keys "$KEYS" "${KEY[@]}" --out "$OUT/$board.dpfw"
done
