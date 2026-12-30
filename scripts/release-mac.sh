#!/bin/bash
# Builds DeckPult for Macs with Apple silicon, ready to publish: app-macos/dist/DeckPult-<version>-mac-arm64.dmg
#
#   scripts/release-mac.sh 1.0.0
#   scripts/release-mac.sh 1.0.0 --local   for this Mac only, never to publish: signed with the "Apple Development" certificate
#                                          in the keychain, so that macOS keeps the app's permissions over an update
#
# Signing is optional; without it the command works and says that the result is unsigned:
#   DECKPULT_SIGN_IDENTITY   name of a "Developer ID Application: …" certificate in the keychain
#   DECKPULT_NOTARY_PROFILE  name of a profile saved with `xcrun notarytool store-credentials`
# So are the firmware updates in the app (docs/FIRMWARE-UPDATE.md); without the key the app has none, and the command says so:
#   DECKPULT_FIRMWARE_KEY    name of the keychain item that holds the release key for firmware
# Setting up new boards needs PlatformIO (`pio`), which builds their firmware; without it the app cannot, and the command says so.
# Nothing is published and no tag is made. Details: app-macos/README.md, "Release".
set -euo pipefail

# The Node.js in the app (D-061). To update: change the version, take the hash of node-v…-darwin-arm64.tar.xz from
# https://nodejs.org/dist/v<version>/SHASUMS256.txt, and run this script, which also tests the plugins with it.
NODE_VERSION=24.24.0
NODE_SHA256=b44dda7ea8b483f634fc68905757ce3f75f20a52467d748a12dfc364eb605960
NODE_TEAM=HX7739G8FX # Node.js Foundation
# esptool writes DeckPult to new boards (D-043). To update: change the version and take the digest that GitHub shows for
# esptool-v…-macos-arm64.tar.gz at https://github.com/espressif/esptool/releases.
ESPTOOL_VERSION=5.7.0
ESPTOOL_TEAM=QWXF6GB4AV # Espressif
ESPTOOL_SHA256=91ed98320f1f591ba9c2895bf3b85bdda1a64542447fc314547dbd67cd43623c

fail() { echo "error: $*" >&2; exit 1; }
step() { printf '\n== %s\n' "$*"; }

VERSION=${1:-}
LOCAL=${2:-}
[[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && $# -le 2 && ( -z $LOCAL || $LOCAL == --local ) ]] ||
  fail "usage: $0 <version> [--local], the version as three numbers such as 1.0.0"
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || fail "needs a Mac with Apple silicon"
# Xcode 26 makes an app that looks for its texts and its editor in this computer's build folder, so it works only here.
XCODE=$(xcodebuild -version 2>/dev/null | awk 'NR == 1 { print int($2) }')
[[ ${XCODE:-0} -ge 27 ]] || fail "needs Xcode 27 or newer (xcode-select shows which one is in use)"
IDENTITY=${DECKPULT_SIGN_IDENTITY:-}
if [[ -n $LOCAL && -z $IDENTITY ]]; then
  # The hash, not the name: two certificates can share a name. Not printed, and in no file of the repository.
  IDENTITY=$(security find-identity -v -p codesigning | awk '/"Apple Development: / { print $2; exit }')
fi
NOTARY=${DECKPULT_NOTARY_PROFILE:-}
[[ -z $NOTARY || $IDENTITY == "Developer ID Application:"* ]] ||
  fail "DECKPULT_NOTARY_PROFILE needs DECKPULT_SIGN_IDENTITY=\"Developer ID Application: …\""

ROOT=$(cd "$(dirname "$0")/.." && pwd)
MAC=$ROOT/app-macos
OUT=$MAC/dist
CACHE=$OUT/cache
WORK=$(mktemp -d)
NAME=DeckPult-$VERSION-mac-arm64.dmg # UpdateCheck.swift looks for this ending
DMG=$WORK/$NAME                      # moved to $OUT once every check has passed
MOUNT=$WORK/mount
cleanup() {
  # Right after its programs ended the image may still count as in use. It is read-only, so force loses nothing.
  if [[ -d $MOUNT ]]; then
    hdiutil detach -quiet "$MOUNT" 2>/dev/null || hdiutil detach -quiet -force "$MOUNT" || true
  fi
  rm -rf "$WORK" || true
}
trap cleanup EXIT
APP=$WORK/image/DeckPult.app
CONTENTS=$APP/Contents
cd "$ROOT"
DIRTY=$(git status --porcelain)

step "Editor, web deck and plugins"
(cd editor && npm ci --silent && npm run --silent build)
(cd tools/virtual-deck && npm ci --silent)
(cd deck-web && npm ci --silent && npm run --silent build)
(cd plugin-host && npm ci --silent && npm run --silent build)

step "App"
swift build --package-path "$MAC" -c release --arch arm64 --product DeckPult
BUILT=$(swift build --package-path "$MAC" -c release --arch arm64 --show-bin-path)

step "Node.js $NODE_VERSION"
NODE_NAME=node-v$NODE_VERSION-darwin-arm64
NODE_ARCHIVE=$CACHE/$NODE_NAME.tar.xz
mkdir -p "$CACHE"
if [[ ! -f $NODE_ARCHIVE ]]; then
  curl -fsSL --proto '=https' -o "$NODE_ARCHIVE.part" "https://nodejs.org/dist/v$NODE_VERSION/$NODE_NAME.tar.xz"
  mv "$NODE_ARCHIVE.part" "$NODE_ARCHIVE"
fi
echo "$NODE_SHA256  $NODE_ARCHIVE" | shasum -a 256 -c - >/dev/null || fail "$NODE_ARCHIVE is not the expected file; delete it and try again"
tar -xf "$NODE_ARCHIVE" -C "$WORK" "$NODE_NAME/bin/node" "$NODE_NAME/LICENSE"
codesign --verify --strict -R "=anchor apple generic and certificate leaf[subject.OU] = \"$NODE_TEAM\"" "$WORK/$NODE_NAME/bin/node" ||
  fail "node is not signed by the Node.js Foundation"

step "Bundle"
mkdir -p "$CONTENTS/MacOS" "$CONTENTS/Helpers" "$CONTENTS/Resources/plugin-host" "$CONTENTS/Resources/Licenses"
cp "$BUILT/DeckPult" "$CONTENTS/MacOS/DeckPult"
strip -S -x "$CONTENTS/MacOS/DeckPult" 2>/dev/null # no debug symbols, which name this computer's folders
cp "$WORK/$NODE_NAME/bin/node" "$CONTENTS/Helpers/node"
cp -R "$BUILT"/*.bundle "$CONTENTS/Resources/"
cp -R plugin-host/dist "$CONTENTS/Resources/plugin-host/dist"
cp "$MAC/Support/DeckPult-App-Info.plist" "$CONTENTS/Info.plist"
plutil -replace CFBundleShortVersionString -string "$VERSION" "$CONTENTS/Info.plist"
plutil -replace CFBundleVersion -string "$(git rev-list --count HEAD)" "$CONTENTS/Info.plist"
python3 - i18n "$CONTENTS" <<'PY'
import json, pathlib, plistlib, sys
source, contents = map(pathlib.Path, sys.argv[1:])
KEYS = {
    "NSBluetoothAlwaysUsageDescription": "macos.bluetooth",
    "NSLocalNetworkUsageDescription": "macos.local_network",
    "NSAppleEventsUsageDescription": "macos.automation",
}
for catalog in source.glob("*.json"):
    strings = json.loads(catalog.read_text("utf-8"))
    texts = {key: strings[name] for key, name in KEYS.items()}
    folder = contents / "Resources" / f"{catalog.stem}.lproj"
    folder.mkdir()
    (folder / "InfoPlist.strings").write_bytes(plistlib.dumps(texts))
    if catalog.stem == "en":
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        (contents / "Info.plist").write_bytes(plistlib.dumps(info | texts))
PY
# The licences of what is inside. Matter's are next to its file, those of fonts and symbols in the editor.
LICENSES=$CONTENTS/Resources/Licenses
cp LICENSE "$LICENSES/DeckPult-GPL-3.0.txt"
cp "$WORK/$NODE_NAME/LICENSE" "$LICENSES/Node.js.txt"
cp "$MAC/.build/checkouts/swift-protobuf/LICENSE.txt" "$LICENSES/SwiftProtobuf.txt"
cp editor/node_modules/svelte/LICENSE.md "$LICENSES/Svelte.txt"

if [[ -n ${DECKPULT_FIRMWARE_KEY:-} ]]; then
  step "Firmware"
  scripts/build-firmware.sh "$VERSION" "$CONTENTS/Resources/Firmware"
fi
BOARDS=
if command -v pio >/dev/null; then
  step "New boards: firmware and esptool $ESPTOOL_VERSION"
  BOARDS=1
  scripts/build-board-images.sh "$VERSION" "$CONTENTS/Resources/Boards"
  ESPTOOL_NAME=esptool-v$ESPTOOL_VERSION-macos-arm64
  ESPTOOL_ARCHIVE=$CACHE/$ESPTOOL_NAME.tar.gz
  if [[ ! -f $ESPTOOL_ARCHIVE ]]; then
    curl -fsSL --proto '=https' -o "$ESPTOOL_ARCHIVE.part" \
      "https://github.com/espressif/esptool/releases/download/v$ESPTOOL_VERSION/$ESPTOOL_NAME.tar.gz"
    mv "$ESPTOOL_ARCHIVE.part" "$ESPTOOL_ARCHIVE"
  fi
  echo "$ESPTOOL_SHA256  $ESPTOOL_ARCHIVE" | shasum -a 256 -c - >/dev/null ||
    fail "$ESPTOOL_ARCHIVE is not the expected file; delete it and try again"
  mkdir "$WORK/esptool"
  tar -xf "$ESPTOOL_ARCHIVE" -C "$WORK/esptool"
  cp "$(find "$WORK/esptool" -type f -name esptool)" "$CONTENTS/Helpers/esptool"
  chmod 755 "$CONTENTS/Helpers/esptool"
  # It keeps Espressif's signature: hardened runtime, no extra rights. It unpacks its own Python at every start, and macOS
  # loads that only into a program signed by the same team.
  codesign --verify --strict -R="anchor apple generic and certificate leaf[subject.OU] = $ESPTOOL_TEAM" "$CONTENTS/Helpers/esptool" ||
    fail "esptool is not signed by Espressif"
  cp "$(find "$WORK/esptool" -type f -name LICENSE)" "$LICENSES/esptool.txt"
fi
if grep -rlF "$HOME/" "$APP"; then fail "these files name this computer's home folder"; fi

step "Signature"
if [[ $IDENTITY == "Developer ID Application:"* ]]; then TIMESTAMP=--timestamp; else TIMESTAMP=--timestamp=none; fi
sign() { codesign --force --sign "${IDENTITY:--}" "$TIMESTAMP" "$@"; } # "-" = no identity
chmod -R u+w "$APP"
xattr -cr "$APP"
sign --options runtime --identifier org.deckpult.node --entitlements "$MAC/Support/Node.entitlements" "$CONTENTS/Helpers/node"
sign --options runtime --entitlements "$MAC/Support/DeckPult.entitlements" "$APP"
codesign --verify --strict --deep "$APP"

step "Disk image"
ln -s /Applications "$WORK/image/Applications"
rm -f "$OUT/$NAME" "$OUT/$NAME.sha256"
hdiutil create -quiet -volname DeckPult -srcfolder "$WORK/image" -fs HFS+ -format ULMO "$DMG"
[[ -z $IDENTITY ]] || sign "$DMG"

if [[ -n $NOTARY ]]; then
  step "Notarization (Apple's servers, some minutes)"
  xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY" --wait --output-format json >"$WORK/notary.json" || true
  read -r STATUS ID < <(python3 -c 'import json,sys; r=json.load(open(sys.argv[1])); print(r.get("status","?").replace(" ","-"), r.get("id","-"))' "$WORK/notary.json") ||
    fail "no answer from notarytool"
  [[ $STATUS == Accepted ]] ||
    fail "Apple answered \"$STATUS\"; reasons: xcrun notarytool log $ID --keychain-profile \"$NOTARY\""
  xcrun stapler staple -q "$DMG"
  spctl --assess --type open --context context:primary-signature "$DMG"
fi

step "Check of the finished image"
hdiutil attach -quiet -readonly -nobrowse -mountpoint "$MOUNT" "$DMG"
SHIPPED=$MOUNT/DeckPult.app
"$SHIPPED/Contents/MacOS/DeckPult" --check-bundle
# macOS examines a program at its first start, which can take seconds; the tests below have time limits.
SECONDS=0
[[ $("$SHIPPED/Contents/Helpers/node" --version) == "v$NODE_VERSION" ]] || fail "the Node.js in the app does not start"
echo "  first start of Node.js: $SECONDS s"
if [[ -n $BOARDS ]]; then
  [[ $("$SHIPPED/Contents/Helpers/esptool" version) == *"$ESPTOOL_VERSION"* ]] || fail "the esptool in the app does not start"
fi
(cd plugin-host && DECKPULT_TEST_NODE="$SHIPPED/Contents/Helpers/node" \
  DECKPULT_TEST_DIST="$SHIPPED/Contents/Resources/plugin-host/dist" npx vitest run test/built-host.test.ts)
[[ -z $NOTARY ]] || spctl --assess --type execute "$SHIPPED"
APP_SIZE=$(du -sh "$SHIPPED" | cut -f1 | tr -d ' ')
mv "$DMG" "$OUT/"
(cd "$OUT" && shasum -a 256 "$NAME" >"$NAME.sha256")

step "Done"
echo "$OUT/$NAME ($(du -h "$OUT/$NAME" | cut -f1 | tr -d ' '); app $APP_SIZE)"
if [[ -n $NOTARY ]]; then
  echo "Signed and notarized: it opens on other Macs without a warning."
elif [[ $IDENTITY == "Developer ID Application:"* ]]; then
  echo "SIGNED, NOT NOTARIZED: other Macs refuse to open it at first. Set DECKPULT_NOTARY_PROFILE."
elif [[ -n $IDENTITY ]]; then
  # A requirement that names the code's hash fits this one build only, and macOS would forget the permissions again.
  if codesign -d -r- "$APP" 2>/dev/null | grep -q cdhash; then fail "the signature does not outlast this build"; fi
  echo "SIGNED FOR THIS MAC ONLY (no Developer ID certificate): other Macs refuse to open it at first."
else
  echo "UNSIGNED: other Macs refuse to open it until the user allows it in System Settings > Privacy & Security,"
  echo "and macOS asks for permissions again after every update."
  [[ -z $LOCAL ]] || echo "WARNING: --local found no \"Apple Development\" certificate (Xcode > Settings > Accounts makes one)."
fi
[[ -n ${DECKPULT_FIRMWARE_KEY:-} ]] ||
  echo "WITHOUT FIRMWARE: this app cannot update decks. Set DECKPULT_FIRMWARE_KEY for a release."
[[ -n $BOARDS ]] || echo "WITHOUT NEW BOARDS: this app cannot set up a board. Install PlatformIO (pio) for a release."
if [[ -n $DIRTY ]]; then
  echo "WARNING: built with uncommitted changes; do not publish this one."
elif [[ -z $LOCAL ]]; then
  NOTES="--generate-notes"
  [[ ! -f $ROOT/docs/releases/$VERSION.md ]] || NOTES="--notes-file '$ROOT/docs/releases/$VERSION.md'"
  echo "To publish it (this also makes the tag v$VERSION):"
  echo "  gh release create v$VERSION '$OUT/$NAME' '$OUT/$NAME.sha256' --target $(git rev-parse HEAD) --title 'DeckPult $VERSION' $NOTES"
fi
