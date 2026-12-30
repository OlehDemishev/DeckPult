# tools/virtual-deck/
Virtual DeckPult: implements the device side of the protocol and of the link layer (`docs/LINK.md`), with scripted
presses, plus a mock host. Used to test the macOS and Windows apps, plugins and boards without a board. Owner: Opus.

- **Wi-Fi:** the deck is the WebSocket **client** of the host app's server (path `/deck`), with the `DPW1` handshake and
  AES-256-GCM packets under the deck's link key. A plain mode without encryption exists for tests on loopback only.
- **USB:** `--pty` puts the deck behind a pseudo terminal: an app opens the printed path like the board's serial port and
  gets frames (`0x00 COBS(envelope | CRC-32) 0x00`) mixed with log lines, exactly as from a board.

## Commands (Node 22, npm)

```sh
cd tools/virtual-deck
npm ci                 # install the exact versions from package-lock.json
npm run gen            # regenerate src/gen/deckpult_pb.ts from ../../proto/deckpult.proto (buf + protoc-gen-es)
npm run gen:check      # fail if src/gen differs from what `npm run gen` produces (CI)
npm run typecheck      # strict TypeScript; also checks that src/index.ts compiles without Node types
npm test               # vitest: protocol fixtures, link vectors, sessions over WebSocket, USB and a real pty
npm run build          # compile to dist/
```

CI (Ubuntu, Node 22): `npm ci && npm run gen:check && npm run typecheck && npm test`. The pty tests need `python3`
(standard library only) and are skipped on Windows.

## Link keys

A link key file holds the deck's 32-byte key as 64 hex digits (whitespace around them is ignored). There is no option to
pass a key on the command line, and neither tool ever prints a key or a Wi-Fi password: envelopes are logged with
`WifiConfig.password` and `WifiConfig.link_key` replaced by `(redacted)`. Test keys only; keep the file private:

```sh
node -e 'console.log(require("crypto").randomBytes(32).toString("hex"))' > /tmp/deck.key && chmod 600 /tmp/deck.key
```

## Testing the host apps

**Wi-Fi.** Register a deck in the app (device id + key, normally handed over by USB, see below), then:

```sh
npm run deck -- --url ws://192.168.1.20:47800/deck --key-file /tmp/deck.key --device-id dp-0a1b2c3d4e5f \
  --board esp32-2424s012 [--script examples/script.json]
```

Without `--script` the deck stays connected, logs every message and reconnects with back-off (1 s doubling to 30 s).

**USB (macOS, Linux).**

```sh
npm run deck -- --pty --board waveshare-esp32-s3-touch-lcd-7b     # prints "pty: /dev/ttys012"
```

Point the app at the printed path. The deck behaves like a board on its USB port: log lines from the start, silence on
the data side until the app sends an `Envelope` with seq 1 (then `Hello`, a fresh session each time), `WifiConfig`
accepted and answered with `WifiStatus`. After a `WifiConfig` the deck also joins the host over Wi-Fi at
`host_address:port` with the received key (no mDNS in the virtual deck), so one run covers the whole set-up. Notes for
app authors:

- A pty has no USB vendor ID: the app's `0x303A` filter cannot find it, so the app needs a developer setting to open a
  given path.
- A pty has no modem lines: asserting DTR/RTS fails (`ENOTTY`/`EINVAL`) and must not be fatal.
- Set the port to raw mode as for a real port. The pty starts in raw mode; opening with `TCSAFLUSH` discards log lines
  written before the app opened it.
- A log line shows up in the app only when the next zero byte arrives (the next frame), as with a board.

`--pty` and `--url` can be combined: two links of one deck, sends on the best one (USB before Wi-Fi).

`deck` options: `--board <id>` (required, a file in `../../boards/`), `--url ws://…/deck` with `--key-file <file>`
(or `--insecure` for loopback URLs only), `--pty`, `--script file.json`, `--slot 0..2` (default 0),
`--device-id dp-<12 hex digits>` (default: made up from board and slot, `dp-02…`), `--boards-dir dir`, `--firmware-key <130 hex
digits>` (takes firmware updates over USB signed with this public key; docs/FIRMWARE-UPDATE.md), `--firmware-goes-back` (restarts into
the old firmware after one). Every message in
both directions is printed as protobuf JSON with its transport; deck log lines start with `#`. Exit code: 0 script
passed, 1 a step failed or the link failed, 2 bad arguments. With `--pty --script` the script starts when an app has
opened the session.

## Mock host

```sh
npm run mock-host -- --port 8765 --layout examples/layout.json --key-file /tmp/deck.key --device-id dp-0a1b2c3d4e5f
npm run deck -- --url ws://127.0.0.1:8765/deck --key-file /tmp/deck.key --device-id dp-0a1b2c3d4e5f \
  --board esp32-2424s012 --slot 1 --script examples/script.json

npm run deck -- --pty --board esp32-2424s012                                       # terminal 1: prints the pty path
npm run mock-host -- --layout examples/layout.json --serial /dev/ttys012 --provision TestNet   # terminal 2
```

The mock host answers `Hello` with `HelloAck` (a random `host_id` per run), pings every 5 s, drops a link silent for
15 s, answers `Ping`, and sends the layout file (if given) page by page on the deck's best link. Wi-Fi follows
`docs/LINK.md` "Who may connect": no `Origin` header, path `/deck` only, at most 8 unauthenticated connections, 5 s to
authenticate, an unknown deck gets a handshake answer and is dropped at its first packet. `--serial <path>` opens a
serial port (a pty from `deck --pty`, or a board's port) with the USB opening rule: `Ping` with seq 1 once per second,
no `Hello` within 5 s = it leaves the port alone. `--provision <ssid>` sends the deck on that port one `WifiConfig` for
this server, with a new random key (or the one from `--key-file`). `--listen 0.0.0.0` accepts decks from the network;
`--insecure` (plain envelopes, no keys) only listens on loopback.

Layout file: `{"layoutId", "revision", "startPageId", "pages": [Page, …]}`, pages in protobuf JSON
(see `examples/layout.json`, built from the golden fixtures).

## Scripts

A script is a JSON array of steps, run in order. The first failing step stops the script.

| Step | Meaning |
|---|---|
| `{"press": "k1"}` | tap tile `k1` on the current page; `"long": true` for a long press |
| `{"wait": 200}` | wait 200 ms |
| `{"expect": {…}, "timeoutMs": 2000}` | wait until the deck matches, fail after the timeout (default 2000 ms) |

`expect` fields (all optional, all must match): `page` (current page id), `layout` (layout id), `revision`,
`tile` (`{"key", "page"?, "label"?, "iconId"?, "bgColor"?, "valueText"?, "progress"?, "on"?}`, page defaults to the
current one; values are what the tile shows now), `settings` (`{"brightness"?, "sleepAfterS"?, "screensaver"?,
"hostSwitchMode"?, "language"?}`), `icon` (`{"id", "size"?}`, a completely received icon), `hid` (key id of the latest
locally run HID action), `hidCount`.

## Device behaviour

- One deck state, any number of links, each with its own session: `seq` from 1, `HelloAck`, staged layout, icon chunks.
  The deck sends on its best link with a completed handshake (USB, then Bluetooth, then Wi-Fi); errors and `Pong` go
  back on the link the message came from. A lost link discards its staged pages.
- Wi-Fi: sends `Hello` right after the handshake. USB: never sends `Hello` unasked; every `Envelope` with seq 1
  (re)starts the session and is answered with `Hello`, not `Pong`; before that the deck ignores the data side.
- Before `HelloAck`, and on a link whose `HelloAck` has another protocol version, only `Hello`, `HelloAck`, `Ping`,
  `Pong` and `Error` are accepted; anything else gets `Error`. A mismatched link is not used for presses.
- No valid message for 15 s: Wi-Fi link closed, USB session ended (the port stays).
- `WifiStatus` after each `HelloAck` (boards with Wi-Fi) and on every change, on the best link. `WifiConfig` only over
  USB (Bluetooth later): answered with `WifiStatus`; an empty `ssid` forgets network and key; over Wi-Fi it gets `Error`.
- `Ping` → `Pong` with the same timestamp.
- Layout: `LayoutBegin`, `LayoutPage`×n, `LayoutCommit`. Pages are staged and become active only on a commit with every
  page present; otherwise `Error` and the current layout stays. A new `LayoutBegin` or a lost link discards staged pages.
- `TileUpdate` and `SettingsUpdate`: absent field = unchanged, present (even empty) = replaced.
- `IconChunk`: chunks must arrive in order (offset 0 restarts an icon); the icon is stored when `total_size` bytes arrived.
- `ActivePage` switches page. Unknown page or tile → `Error{in_reply_to}`.
- Presses: HID tiles and HID toggles run on the device (recorded in `deck.hidLog`, no message); folders switch page
  locally (a folder without a target goes back); everything else (host tiles, host toggles, widgets, encoders) sends
  `KeyEvent` DOWN, UP (long: DOWN, LONG, UP). A host toggle changes state only on `TileUpdate.toggle_state`.

## Code

- `src/index.ts` — browser-safe core, reused by `deck-web`: `VirtualDeck`, `helloFromBoard`, scripts, the link layer
  (`src/link/`: USB framing with CRC-32 and COBS, the Wi-Fi handshake and AES-GCM channel, the Wi-Fi
  client, timings), log redaction, generated protobuf.
- `src/node/` — Node only: `MockHost` (http + ws server, serial links), the CLI and the serial bridge wrapper.
  `scripts/serial-bridge.py` creates the pty (or opens a serial device) with Python's standard `pty`/`termios` modules,
  because Node cannot without a native module. `bin/` — CLI entry points (re-included by `.gitignore`: the repository
  root ignores `bin/` for .NET).
- `src/gen/` — generated, committed; never edit by hand.

## Dependencies

| Package | Version | Licence | Use |
|---|---|---|---|
| @bufbuild/protobuf | 2.17.0 | Apache-2.0 AND BSD-3-Clause | protobuf runtime |
| @noble/ciphers | 2.5.0 | MIT | AES-GCM where WebCrypto is missing (pages over HTTP) |
| @noble/hashes | 2.5.0 | MIT | HKDF, SHA-256 |
| ws | 8.23.3 | MIT | mock host server (Node only) |
| @bufbuild/buf | 1.76.0 | Apache-2.0 | dev: code generation |
| @bufbuild/protoc-gen-es | 2.17.0 | Apache-2.0 | dev: code generation |
| typescript | 6.0.3 | Apache-2.0 | dev |
| vitest | 5.1.2 | MIT | dev: tests (pulls in lightningcss, MPL-2.0) |
| @types/node | 22.20.8 | MIT | dev |
| @types/ws | 8.18.2 | MIT | dev |

No other dependencies: the pseudo terminal uses Python's standard
library (`python3` must be installed; nothing is shipped or downloaded).
