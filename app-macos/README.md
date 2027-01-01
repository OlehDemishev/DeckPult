# app-macos/
Swift menu-bar shell: transports (USB CDC, CoreBluetooth GATT, WebSocket), action runner + allowlist, active-app watcher,
macro recorder, esptool flasher, WKWebView hosting the shared editor. Owner: Opus.

Phase 2 state: the menu-bar app connects to decks over USB, Bluetooth and Wi-Fi (docs/LINK.md), exchanges Hello /
HelloAck / Ping / Pong, lists connected decks with their best link and a firmware-mismatch note, and sets a deck up for
Wi-Fi over USB or Bluetooth ("Set up Wi-Fi…"). The Bluetooth link is provisional until risk test R1 passes on a board.

Phase 3 state: one layout document per deck is stored on this Mac and kept in step with the deck (docs/EDITOR.md):
send, icon upload, pull, conflicts and retries. The menu opens the layout editor (`editor/`, in a WKWebView) for one
deck ("Edit Layout…") or for all ("Open Layout Editor…"). Decks are shown by name everywhere (the user's, or
"DeckPult 4E5F" from the device id) and stay known while they are away.

Phase 5 state: the app runs the shared plugin host (`plugin-host/`, build it first) and gives plugins their settings from the
Keychain ([docs/PLUGINS.md](../docs/PLUGINS.md)). In `DeckPultLayouts`: `PluginHub` (WebSocket server), `PluginHostProcess` (the Node
process), `PluginSettingsStore` (Keychain), `ProcessRunner` (commands with limits), `AppLocator` (which applications open without
approval), `InstanceLock` (one copy per data folder). With `DECKPULT_DATA_DIR` plugin settings go to a separate Keychain service.

## Layout

| Path | What |
|---|---|
| `Sources/DeckPultProtocol/` | Protocol messages. `Generated/` is written by `scripts/gen-proto.sh`; never edit it. |
| `Sources/DeckPultCore/` | Platform-neutral logic: `Strings` (i18n lookup, English fallback, `{placeholder}` substitution). |
| `Sources/DeckPultLink/` | Links to decks, no UI (see below). |
| `Sources/DeckPultLayouts/` | Layouts and icons, no UI (see below). |
| `Sources/DeckPultEditorHost/` | The editor window: WKWebView, the `deckpult://editor/` scheme handler, the bundled editor. |
| `Sources/DeckPultApp/` | The menu-bar app (SwiftUI `MenuBarExtra`, accessory activation policy: no Dock icon), the Wi-Fi set-up window, the Edit menu. |
| `Support/` | Info.plist linked into the `swift run` executable (Bluetooth usage description), Info.plist and entitlements of the `.app` (see "Release"). |
| `Plugins/BundleI18n/` | Build-tool plugin: copies `<repo>/i18n/*.json` into `DeckPultCore`'s resource bundle at build time. |
| `Plugins/BundleEditor/` | Build-tool plugin: copies `<repo>/editor/dist` and `<repo>/deck-web/dist` (if built) into `DeckPultEditorHost`'s resources as `Editor/` and `WebDeck/`. |
| `Tests/DeckPultTests/` | Swift Testing: protocol fixtures (`tests/protocol-fixtures/`) and i18n. |
| `Tests/DeckPultLayoutsTests/` | Swift Testing: every row of the decision table, sends, pulls, icons, failures and conflicts against a fake deck through the real registry; files and corruption; the bridge; golden icons (`tests/icons/`); the virtual deck end to end over a pseudo terminal (when Node and `npm ci` in `tools/virtual-deck` are there). |
| `Tests/DeckPultEditorHostTests/` | Swift Testing: file serving and path checks; a fixture page in a real WKWebView that drives the bridge, tries an iframe message, navigation and a new window. |
| `Tests/DeckPultLinkTests/` | Swift Testing: link vectors (`tests/link-vectors.json`), sessions on a fake clock, registry failover, serial end to end over a pseudo terminal, Wi-Fi end to end over loopback, Bluetooth with a fake central and fake peers. |

## Link layer (`DeckPultLink`)

| File | What |
|---|---|
| `Link.swift` | `LinkKind` (USB < Bluetooth < Wi-Fi), `LinkChannel` (what every transport implements), `ChannelEvent`, `CloseReason`, size limits, injectable `LinkClock`. |
| `Codec/SerialFrames.swift` | CRC-32, COBS, USB frames; `SerialFrameDecoder` splits the byte stream into envelopes and log text and never buffers more than one maximal frame. |
| `Session/SessionMachine.swift` | The session of docs/LINK.md as a pure state machine (no I/O, no timers), shared by all transports. |
| `Registry/DeviceRegistry.swift` | Main-actor registry: one `DeckDevice` per `device_id`, best live link, failover, `send(_:to:over:)`, `messages()`. |
| `USB/` | `USBSerialMonitor` (IOKit, vendor ID 0x303A, `/dev/cu.*` only), `SerialChannel` (open, termios, I/O on its own queue), `USBManager` (when to open, leave alone, retry). |
| `Bluetooth/` | `BluetoothCentral` / `BluetoothPeer` (what the link needs from CoreBluetooth; faked in tests), `BluetoothChannel` (frames on RX/TX, write pacing), `BluetoothManager` (finding decks, when to open, let go, retry), `CoreBluetoothCentral` (the real one), `ProcessResponsibility`. |
| `WiFi/` | `WifiServer` (Network.framework TCP listener, own HTTP upgrade + WebSocket framing), `SecureChannel` (DPW1 handshake, HKDF, AES-GCM), `WifiService` (listener on/off, set-up), `HostAddress`. |
| `Keys/LinkKeyStore.swift` | `LinkKeyStore` (Keychain or in memory), `LinkKeyVault` (actor: keeps Keychain calls off the main actor). |
| `LinkCoordinator.swift` | Wires it all together for the app. |

Every transport is a `LinkChannel` handed to `DeviceRegistry.adopt`; the registry, the session and the menu do not
know which one they talk to.

Design notes:
- **USB.** A port is opened with `O_NONBLOCK | O_NOCTTY`, `TIOCEXCL` and a non-blocking `flock` (esptool/pyserial
  with `exclusive=True` takes the same lock, so neither side steals the port). Raw 8N1, no flow control, and `HUPCL`
  cleared, so closing the port does not drop DTR and RTS (that line change can reset the chip). DTR and RTS are
  asserted together in one `TIOCMBIS` call and never touched again; a failing call is logged, not fatal (pseudo
  terminals have no modem lines). Output still pending at close is flushed away (`tcflush`), so `close` never waits
  for a deck that is gone; all port I/O runs on a per-port queue. A port that never answered with `Hello` within 5 s
  is closed and left alone until it is plugged in again; a busy port, and a port whose deck answered and then fell
  silent, are retried every 5 s. After wake every linked port gets a fresh session.
- **Bluetooth.** The app never scans and never pairs: the deck is paired as a keyboard in System Settings and the
  system connects it. A deck that answered once is remembered (`bluetooth.decks` in the preferences) and, while the
  system does not list it, asked for with a pending connect (`retrievePeripherals`). macOS has no connection events for such peripherals (`registerForConnectionEvents` is iOS only),
  so the app asks `retrieveConnectedPeripherals(withServices:)` for the data service every 3 s (a local call to the
  Bluetooth daemon, no radio). It then connects for its own use, discovers the service, subscribes to TX and pings
  like on USB. RX is written without response, in pieces of `maximumWriteValueLength(for: .withoutResponse)`, only
  while `canSendWriteWithoutResponse` (the rest waits for `peripheralIsReady`); more than 256 KB unsent closes the link.
  No `Hello` within 5 s, a missing service or a failed subscription: unsubscribe, cancel the app's own connection
  (`cancelPeripheralConnection` leaves the system's keyboard connection alone) and try again after 30 s,
  or at once when the deck reconnects. A deck that answered and fell silent is retried after 5 s; one that disconnects and comes back
  is retried at once. Bluetooth off, not allowed, unsupported or resetting ends only the Bluetooth links. CoreBluetooth
  runs on the main queue (a few notifications per second at most); the protocol seam keeps CoreBluetooth out of the
  tests, which never create a `CBCentralManager`.
- **Sessions** use the suspending clock: time asleep does not count against the 15 s idle limit.
- **Wi-Fi.** Network.framework's WebSocket server shows the request headers to `setClientRequestHandler`, but neither
  the request path nor which connection the request belongs to. Because other paths must be refused, the app accepts
  plain TCP and parses the HTTP upgrade itself (`WebSocketUpgrade`: `GET /deck`, no `Origin` header, version 13),
  then frames messages with `WebSocketFrameParser` (masked client frames, size checked from the frame header before
  anything is buffered). There is no unencrypted mode. Port 47800, then the port used last time, then any free port;
  Bonjour `_deckpult._tcp` with TXT `id=<host_id>`. At most 8 unauthenticated connections, 5 s to authenticate.
  An unknown `device_id` gets a normal host hello and is dropped at its first packet. The listener runs only while at
  least one deck has a key.
- **Keys.** One random 32-byte key per deck in the login Keychain (generic passwords, service `org.deckpult.link-key`, not
  synchronised). The `host_id` is no secret: it is in the app's preferences, created when the first deck connects.
- **Wi-Fi set-up** sends `WifiConfig` only over USB or Bluetooth. The password is typed by the user, sent once
  and kept nowhere; closing the window discards it. `host_address` is the IPv4 address of a real network interface
  (not VPN, AirDrop, VM bridges or loopback), preferring the one with the default route. "Turn off Wi-Fi on the deck"
  sends an empty `WifiConfig`, then deletes the key.
- **Logging** (`os.Logger`, subsystem `org.deckpult.app`) never contains keys, passwords or message contents; the
  deck's own log lines are logged at debug level as private. Watch with
  `log stream --level debug --predicate 'subsystem == "org.deckpult.app"'`.

## Layouts (`DeckPultLayouts`)

| File | What |
|---|---|
| `LayoutDocument.swift` | The document (`format` 1; pages as canonical proto3 JSON through SwiftProtobuf) and every limit of docs/EDITOR.md. |
| `IconFile.swift` | Icon ids (`i-` + 20 hex digits of SHA-256) and the `DPI1` format check. |
| `DocumentStore.swift` | `decks/<device_id>.json` (document, name, last `Hello`, `syncedRevision`, `edited`, `sendRequested`) and `icons/<icon_id>.dpi`. |
| `LayoutSync.swift` | The decision table, send, icon upload, pull, conflicts, failures, progress; the list of known decks. |
| `EditorBridge.swift` | The editor's JSON requests and events (docs/EDITOR.md, "Bridge"), with strict parameter checks; no WebKit. |
| `JSONValue.swift`, `SyncTypes.swift` | Exact JSON values; `Sync`, `Device` and errors. |

Design notes:
- **Files.** Under `~/Library/Application Support/DeckPult`. Every write goes to a hidden temporary file in the same
  folder and is renamed over the old one. A file that cannot be read becomes `<name>.bad` (or `<name>.<n>.bad`) and is
  logged; it is never overwritten. Ids are checked against their exact form before they become part of a path. At start,
  leftover temporary files and icons that no document uses are deleted; an icon file whose content does not fit its id
  becomes `.bad` when it is read.
- **One transfer per deck, on one link.** `DeviceRegistry.sendTracked` returns the link and `seq` of each message and
  refuses to continue on another link; `DeviceRegistry.events()` carries link changes and messages (Pongs included, for
  their `ack`) in one ordered stream. Every `LayoutBegin`, `LayoutPage`, `LayoutCommit` and `IconChunk` is followed by
  a `Ping` and waits for an `ack` of it (LINK.md rule 7); an `Error` whose `in_reply_to` is one of the transfer's
  messages fails it. A send succeeded when `LayoutState` with its id and revision arrives. If the deck's best link
  changes, the transfer fails and starts again on the next `LayoutState`.
- **Retries.** A failed send stays requested and is tried again on the next `LayoutState` (a reconnect) or when the user
  presses Send; saving does not retry it, so a refused layout is not sent again on every edit. Icons refused on a link are
  not tried again on it. A pull answers within 15 s or fails (`timeout`).
- **Readings where docs/EDITOR.md says nothing** (to be settled there): a pending `layout.send` counts like an edit when the deck
  shows another layout (conflict, not a silent pull); `layout.send` during a conflict is `busy`; `layout.resolve` also
  works without a conflict (keep "deck" = read the deck's layout back); a `layout.send` made during a send is sent after
  it.
- **Nothing private in the log**: no labels, text actions, layouts or icons; ids, revisions and error codes only.

## Editor window (`DeckPultEditorHost`)

- The editor is served from the app's own resources under `deckpult://editor/` by a `WKURLSchemeHandler`: decoded path
  segments only (no `..`, no hidden files, no symlinks out of the folder), MIME types by extension, a
  `Content-Security-Policy` header on top of the editor's own (no network: `connect-src 'self'`), `no-store`.
- Bridge messages (`window.webkit.messageHandlers.deckpult.postMessage(text)`) are accepted only from the main frame of
  that origin; answers and events go to `window.deckpultReceive(text)` (`callAsyncJavaScript`, no string building).
  Every other navigation, every new window and every download is refused. The web view uses a non-persistent data store.
  Web Inspector is enabled in debug builds only.
- `<input type=file>` opens the system's open panel as a sheet. The Edit menu (hidden in a menu-bar app, but its key
  equivalents work) makes Cmd-C/V/X/A/Z reach the web view after the page had its chance.
- `editor/dist` is bundled when it exists at build time (`npm ci && npm run build` in `editor/`). Without it the app
  builds and the window says that the editor is missing.

## What macOS may ask

- **Bluetooth**: at launch the app starts CoreBluetooth, and macOS asks once whether DeckPult may use Bluetooth. Decline
  and Bluetooth decks are not linked; USB and Wi-Fi keep working. Change it in System Settings > Privacy & Security >
  Bluetooth. macOS ends a process that uses CoreBluetooth while the app it is attributed to has no
  `NSBluetoothAlwaysUsageDescription`, and a bare executable started from a shell is attributed to the terminal (Terminal
  has none). So `swift run` builds embed `Support/DeckPult-Info.plist` (linker section `__TEXT,__info_plist`), and the
  executable first replaces itself with a copy that is responsible for itself (same pid, see `ProcessResponsibility`);
  the dialog then names DeckPult. If that is impossible, the app leaves Bluetooth off instead of touching it.

- **Local network** (macOS 15 and newer): the first time the app advertises itself over Bonjour, that is when the
  first deck gets a Wi-Fi key, macOS asks whether DeckPult may find and connect to devices on the local network.
  Without it decks cannot find the computer by mDNS (they still try `host_address`). Change it later in System
  Settings > Privacy & Security > Local Network.
- **Firewall**: if the macOS firewall is on, it asks once whether DeckPult may accept incoming network connections.
  Decline and Wi-Fi decks cannot connect; USB keeps working. Change it in System Settings > Network > Firewall > Options.
- **Keychain**: an unsigned build (`swift run`) is identified by its code hash, so after a rebuild macOS may ask whether
  DeckPult may use its own Keychain items ("Always Allow" is fine). Signed `.app` builds do not have this problem.
- No dialog appears while no deck has a Wi-Fi key: the listener is not started then.

## Developer settings (debug builds only)

- `DECKPULT_DATA_DIR=/tmp/deckpult-data` keeps documents and icons in that folder instead of Application Support.
- `DECKPULT_EDITOR_URL=http://localhost:5173` loads the editor from Vite's dev server (`npm run dev` in `editor/`);
  only `http://localhost:<port>` and `http://127.0.0.1:<port>` are accepted.
- `DECKPULT_OPEN_EDITOR=1` opens the editor window at launch.
- `DECKPULT_OPEN_SETTINGS=1` opens the Settings window at launch; a section name (`decks`, `pagesByApp`, `plugins`, `weather`,
  `commands`, `permissions`) opens that section.
- `DECKPULT_FIRMWARE_DIR=<folder>` offers decks the update files in it (docs/FIRMWARE-UPDATE.md, "Trying it in development").
- `DECKPULT_WINDOW_PICTURES=<folder>` writes the setup guide, the new-board window, every Settings
  section and the menu bar panel as PNG files and quits. With an empty
  `DECKPULT_DATA_DIR` Bluetooth stays off, so such a copy does not touch a real deck.
- `DECKPULT_WEB_DECK=<device id>.<key>` tries the web deck without touching USB, Bluetooth or the Keychain: open
  `http://localhost:47800/#<device id>.<key>` (`dp-02` and ten hex digits; 32 bytes in base64url). Use it with a data folder of its own.
- `DECKPULT_OPEN_WEB_DECK=1` opens the window with a new web deck's code.
- `DECKPULT_SHOW_MENU_PANEL=1` shows the menu bar panel in an ordinary window, so it can be captured.

## Developer setting: extra serial path

`DECKPULT_SERIAL_PATH=/dev/ttys012 swift run --package-path app-macos DeckPult` opens one extra serial path in addition
to the Espressif USB ports, with the same rules (it is opened at launch, so start whatever provides it first; if it gives
no `Hello` within 5 s it is left alone until the app restarts). Meant for the virtual deck's pseudo terminal:
`npm run deck -- --pty --board waveshare-esp32-s3-touch-lcd-7b` in `tools/virtual-deck` prints the path.

`i18n/` at the repo root is the only source of the UI strings; no copies are committed here. The app picks the first
language from the macOS language list that has a catalog (`de-AT` → `de`), otherwise English; a key missing in that
language falls back to English, then to the key itself.

## Commands

Requires Xcode 16 or newer (Swift 6 toolchain with Swift Testing). Run from the repo root:

```sh
swift build --package-path app-macos                  # build everything
(cd editor && npm ci && npm run build)                # optional: the editor the app bundles
swift test  --package-path app-macos                  # fixture, i18n, link, layout and editor tests (no hardware, no Keychain)
swift run   --package-path app-macos DeckPult         # start the menu-bar app (look for the grid icon; Quit or Ctrl-C)
```

`scripts/gen-proto.sh` also builds `protoc-gen-swift` from this package (`--product protoc-gen-swift`), so the
`swift-protobuf` version in `Package.swift` is pinned exactly and pins the generated code too.

## Setup guide

`GuideView`, the first run of D-043: a deck on the cable (with the way to "New boards" below), Bluetooth, ready-made pages in the
editor (`presets.open`), what macOS asks for. It opens by itself while no deck is known and it was never closed
(`AppPreferences.wantsGuide`); later from Settings > General or the empty menu bar panel. When it opens at launch, the app starts
Bluetooth only on "Use Bluetooth", so macOS asks after the explanation. Without that click it asks at the next launch.

## New boards

Settings > Decks > "Set Up a New Board…" (`BoardSetupView`, `BoardFlasher`) runs esptool twice: `flash-id`, which only reads, then
`write-flash --erase-all 0x0` with the board's image. Nothing is erased if the board does not answer, has another chip or less
flash than the chosen one, or is a deck this Mac knows (until the user agrees). While it runs, `USBManager.hold` keeps the app
off every port without a deck; working links go on. The entry is there only if the app has esptool and the images.
To try it from source (uses PlatformIO's esptool; this erases the connected board):

```sh
scripts/build-board-images.sh 0.0.1 /tmp/boards
DECKPULT_BOARDS_DIR=/tmp/boards swift run --package-path app-macos DeckPult
```

## Release

```sh
scripts/release-mac.sh 1.0.0     # app-macos/dist/DeckPult-1.0.0-mac-arm64.dmg and its .sha256
```

One command builds the editor, the plugins and the app, puts them with Node.js into `DeckPult.app`, signs it and makes a disk
image. Then it checks the image as it is: every part is inside (`DeckPult --check-bundle`), and the built plugin host passes its
tests with the Node of the app. An image that fails is not kept. The script publishes nothing and makes no tag; it prints the
`gh release create` command, with the notes of `docs/releases/<version>.md` when that file exists. Needs what "Commands" needs, but Xcode 27 or newer,
plus Node 22.13 or newer. Macs with Apple silicon only.

- **Node.js** (D-049). The official build from nodejs.org, version and SHA-256 pinned in the script and its signature checked (Node.js
  Foundation). It is signed again with one right instead of six: `allow-jit`. Update it with every Node security release: change
  the two lines at the top of the script. In a bundle the app uses this Node and its own plugin host only; `swift run` still
  takes the installed Node.
- **Signing.** Without credentials the result has only an ad-hoc signature and the script says UNSIGNED: another Mac opens it only
  after System Settings > Privacy & Security > Open Anyway, and macOS asks for permissions and Keychain access again after each
  update. With credentials, set once per shell:

  ```sh
  xcrun notarytool store-credentials deckpult      # once per Mac; asks for the Apple ID, team id and app password
  export DECKPULT_SIGN_IDENTITY="Developer ID Application: NAME (TEAMID)"   # as `security find-identity -v` shows it
  export DECKPULT_NOTARY_PROFILE=deckpult
  ```

  The script then signs with a timestamp, has Apple notarize the image, staples the ticket and asks Gatekeeper. An "Apple
  Development" certificate works as an identity too, for this Mac only.
- **A build for this Mac only:** `scripts/release-mac.sh 1.0.0 --local` signs with the first "Apple Development" certificate in the
  keychain (or `DECKPULT_SIGN_IDENTITY`). macOS ties a permission such as Accessibility to the signature: that of an ad-hoc build
  is its own hash, so after an update DeckPult still stands in the list, switched on, and may press no key. A certificate stays the
  same from build to build. Without one the command warns and signs ad hoc. Never publish such a build: the certificate has your
  name in it. Going from an ad-hoc build to a signed one needs the permissions once more, and the Keychain may ask again.
- **Hardened runtime** is on in every case, so an unsigned build behaves like a signed one. Rights: `Support/*.entitlements`. Permission
  texts: `macos.*` in `i18n/`, for macOS in the user's system language.
- **Update check.** Settings asks GitHub for the latest release, compares its tag (`v1.2.3`) with the app's version and offers it only if it
  has a file ending in `-mac-arm64.dmg`. Drafts and pre-releases are not offered.
- **Firmware for decks** (docs/FIRMWARE-UPDATE.md) goes into the app when `DECKPULT_FIRMWARE_KEY` names the keychain item with the
  release key. This needs PlatformIO. Without the key the script says WITHOUT FIRMWARE, and that app cannot update decks.
- **New boards** (D-072). With PlatformIO installed the script also builds the complete images for new boards
  (`scripts/build-board-images.sh`) and downloads esptool from Espressif's GitHub release, version and SHA-256 pinned like Node's.
  It keeps Espressif's own signature, which is checked.
  No key is needed. Without `pio` the script says WITHOUT NEW BOARDS, and that app does not offer to set up a board.
- **Licences** of what is inside are in `Contents/Resources/Licenses`, those of fonts, symbols and matter.js next to their files.

Build output goes to `app-macos/.build/` and `app-macos/dist/` (both gitignored).
