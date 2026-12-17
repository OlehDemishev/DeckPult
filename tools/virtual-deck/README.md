# tools/virtual-deck/
Virtual DeckPult: implements the device side of the protocol over WebSocket, with scripted presses. Used to test the
apps and plugins without a board. Owner: Opus.

The deck is the WebSocket **client** and connects to the host app's server (a browser deck can only be a client).
Every binary WebSocket message carries exactly one protobuf `Envelope`.

## Commands (Node 22, npm)

```sh
cd tools/virtual-deck
npm ci                 # install the exact versions from package-lock.json
npm run gen            # regenerate src/gen/deckpult_pb.ts from ../../proto/deckpult.proto (buf + protoc-gen-es)
npm run gen:check      # fail if src/gen differs from what `npm run gen` produces (CI)
npm run typecheck      # strict TypeScript; also checks that src/index.ts compiles without Node types
npm test               # vitest: protocol fixtures + end-to-end sessions over a local WebSocket
npm run build          # compile to dist/
```

CI (Ubuntu, Node 22): `npm ci && npm run gen:check && npm run typecheck && npm test`.

## Try it by hand

```sh
npm run mock-host -- --port 8765 --layout examples/layout.json       # terminal 1, listens on 127.0.0.1 only
npm run deck -- --url ws://127.0.0.1:8765 --board esp32-2424s012 --slot 1 --script examples/script.json   # terminal 2
```

`deck` options: `--url` (required), `--board <id>` (required, a file in `../../boards/`), `--script file.json`,
`--slot 0..2` (default 0), `--device-id id` (default `vd-<board>-<slot>`), `--boards-dir dir`.
Without `--script` the deck stays connected and logs every message until Ctrl-C. Every message in both directions is
printed as protobuf JSON. Exit code: 0 script passed, 1 a step failed or the link failed, 2 bad arguments.

The mock host answers `Hello` with `HelloAck`, answers `Ping`, and sends the layout file (if given) page by page.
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

- Sends `Hello` first (filled from `boards/<id>.json`, transport Wi-Fi) and waits for `HelloAck`; anything else from
  the host before `HelloAck` (except `Ping`) gets `Error`. `seq` starts at 1 on every link; `ack` is the last seq received.
- `Ping` → `Pong` with the same timestamp.
- Layout: `LayoutBegin`, `LayoutPage`×n, `LayoutCommit`. Pages are staged and become active only on a commit with every
  page present; otherwise `Error` and the current layout stays. A new `LayoutBegin` or a lost link discards staged pages.
- `TileUpdate` and `SettingsUpdate`: absent field = unchanged, present (even empty) = replaced.
- `IconChunk`: chunks must arrive in order (offset 0 restarts an icon); the icon is stored when `total_size` bytes arrived.
- `ActivePage` switches page. Unknown page or tile → `Error{in_reply_to}`.
- Presses: HID tiles and HID toggles run on the device (recorded in `deck.hidLog`, no message); folders switch page
  locally (a folder without a target goes back); everything else (host tiles, host toggles, widgets, encoders) sends `KeyEvent` DOWN, UP (long: DOWN, LONG, UP).
  A host toggle changes state only on `TileUpdate.toggle_state`.

## Code

- `src/index.ts` — browser-safe core (`VirtualDeck`, `helloFromBoard`, scripts, generated protobuf); reused by `deck-web`.
- `src/node/` — Node only: `MockHost` (ws server) and the CLI. `bin/` — CLI entry points.
- `src/gen/` — generated, committed; never edit by hand.

## Dependencies

| Package | Version | Licence | Use |
|---|---|---|---|
| @bufbuild/protobuf | 2.17.0 | Apache-2.0 AND BSD-3-Clause | protobuf runtime |
| ws | 8.23.3 | MIT | mock host server (Node only) |
| @bufbuild/buf | 1.76.0 | Apache-2.0 | dev: code generation |
| @bufbuild/protoc-gen-es | 2.17.0 | Apache-2.0 | dev: code generation |
| typescript | 6.0.3 | Apache-2.0 | dev |
| vitest | 5.1.2 | MIT | dev: tests (pulls in lightningcss, MPL-2.0) |
| @types/node | 22.20.8 | MIT | dev |
| @types/ws | 8.18.2 | MIT | dev |
