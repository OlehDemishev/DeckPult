# app-macos/
Swift menu-bar shell: transports (USB CDC, CoreBluetooth GATT, WebSocket), action runner + allowlist, active-app watcher,
macro recorder, esptool flasher, WKWebView hosting the shared editor. Owner: Opus.

Phase 0 state: a menu-bar app that shows the app name, "No device connected" and Quit. Nothing else yet.

## Layout

| Path | What |
|---|---|
| `Sources/DeckPultProtocol/` | Protocol messages. `Generated/` is written by `scripts/gen-proto.sh`; never edit it. |
| `Sources/DeckPultCore/` | Platform-neutral logic: `Strings` (i18n lookup, English fallback, `{placeholder}` substitution). |
| `Sources/DeckPultApp/` | The menu-bar app (SwiftUI `MenuBarExtra`, accessory activation policy: no Dock icon). |
| `Plugins/BundleI18n/` | Build-tool plugin: copies `<repo>/i18n/*.json` into `DeckPultCore`'s resource bundle at build time. |
| `Tests/DeckPultTests/` | Swift Testing: protocol fixtures (`tests/protocol-fixtures/`) and i18n. |

`i18n/` at the repo root is the only source of the UI strings; no copies are committed here. The app picks the first
language from the macOS language list that has a catalog (`de-AT` → `de`), otherwise English; a key missing in that
language falls back to English, then to the key itself.

## Commands

Requires Xcode 16 or newer (Swift 6 toolchain with Swift Testing). Run from the repo root:

```sh
swift build --package-path app-macos                  # build everything
swift test  --package-path app-macos                  # fixture + i18n tests
swift run   --package-path app-macos DeckPult         # start the menu-bar app (look for the grid icon; Quit or Ctrl-C)
```

`scripts/gen-proto.sh` also builds `protoc-gen-swift` from this package (`--product protoc-gen-swift`), so the
`swift-protobuf` version in `Package.swift` is pinned exactly and pins the generated code too.

`swift run` starts a bare executable, not a signed `.app` bundle. That is enough for Phase 0; the `.app` bundle
(Info.plist, `LSUIElement`, Bluetooth usage strings, signing) comes with Phase 2 when the app needs OS permissions.

Build output goes to `app-macos/.build/` (gitignored).
