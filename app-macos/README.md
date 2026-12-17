# app-macos/
Swift menu-bar shell: transports (USB CDC, CoreBluetooth GATT, WebSocket), action runner + allowlist, active-app watcher,
macro recorder, esptool flasher, WKWebView hosting the shared editor. Owner: Opus.

Phase 2 state: the menu-bar app connects to decks over USB, Bluetooth and Wi-Fi (docs/LINK.md), exchanges Hello /
HelloAck / Ping / Pong, lists connected decks with their best link and a firmware-mismatch note, and sets a deck up for
Wi-Fi over USB or Bluetooth ("Set up Wi-Fi…"). The Bluetooth link is provisional until risk test R1 passes on a board.

## Layout

| Path | What |
|---|---|
| `Sources/DeckPultProtocol/` | Protocol messages. `Generated/` is written by `scripts/gen-proto.sh`; never edit it. |
| `Sources/DeckPultCore/` | Platform-neutral logic: `Strings` (i18n lookup, English fallback, `{placeholder}` substitution). |
| `Sources/DeckPultLink/` | Links to decks, no UI (see below). |
| `Sources/DeckPultApp/` | The menu-bar app (SwiftUI `MenuBarExtra`, accessory activation policy: no Dock icon) and the Wi-Fi set-up window. |
| `Support/DeckPult-Info.plist` | Info.plist linked into the `swift run` executable (Bluetooth usage description). |
| `Plugins/BundleI18n/` | Build-tool plugin: copies `<repo>/i18n/*.json` into `DeckPultCore`'s resource bundle at build time. |
| `Tests/DeckPultTests/` | Swift Testing: protocol fixtures (`tests/protocol-fixtures/`) and i18n. |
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
  system connects it. macOS has no connection events for such peripherals (`registerForConnectionEvents` is iOS only),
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
swift test  --package-path app-macos                  # fixture, i18n and link tests (no hardware, no Keychain)
swift run   --package-path app-macos DeckPult         # start the menu-bar app (look for the grid icon; Quit or Ctrl-C)
```

`scripts/gen-proto.sh` also builds `protoc-gen-swift` from this package (`--product protoc-gen-swift`), so the
`swift-protobuf` version in `Package.swift` is pinned exactly and pins the generated code too.

`swift run` starts a bare executable, not a signed `.app` bundle. The `.app` bundle (Info.plist with
`LSUIElement`, `NSLocalNetworkUsageDescription` and `NSBonjourServices` = `_deckpult._tcp`, localised Bluetooth usage
string, signing) is still to come; without `NSLocalNetworkUsageDescription` macOS shows its generic local-network prompt.

Build output goes to `app-macos/.build/` (gitignored).
