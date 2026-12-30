# DeckPult — editor, layouts and icons

How a layout gets from the editor (`editor/`, Svelte, in a web view) through the native app onto a deck. Binding for the
editor, both apps, the firmware and the virtual deck. Transport rules are in [LINK.md](LINK.md), message definitions in
`proto/deckpult.proto`.

## Who does what
| Part | Job |
|---|---|
| Editor | Everything visible: pages, tiles, preview, undo, turning a picture into an icon. Knows no transport and no file. |
| App (shell) | Stores one document per deck and the icons, sends them to the deck, reads them back, reports the state. |
| Deck | Stores the layout and the icons it uses, shows them, says what it has (`LayoutState`). |

## Layout document
JSON, one per deck. `pages` are `deckpult.v0.Page` messages in the **canonical proto3 JSON form**, so the apps convert them
with their protobuf library and never by hand.

```json
{
  "format": 1,
  "layoutId": "0b0c6c7e-6f0e-4a6e-9a6b-0f6f2a1f4d55",
  "revision": 4,
  "startPageId": "home",
  "rotation": 0,
  "pages": [{ "pageId": "home", "name": "Home", "cols": 5, "rows": 3, "tiles": [] }]
}
```

Limits, checked by the editor (with a message to the user) and again by the app (error `invalid_layout`): 1 to 32 pages;
ids of pages and tiles 1 to 23 bytes of `A-Z a-z 0-9 _ -`, page ids unique in the layout, tile ids unique on their page; at
most 64 tiles per page; tiles 1 or 2 cells in each direction, inside the grid and not overlapping; labels and names at most
47 bytes of UTF-8; a `LayoutPage` envelope within LINK.md rule 5; every folder target and the start page exist. With the grid left to
the deck tiles are checked against 8 x 8. `cols` and `rows` are both 0 (the deck chooses) or 1 to 8 and 1 to 8. An unknown `format` is refused, never rewritten.

`rotation` (D-046) says how far the deck is turned clockwise from its native position: 0, 90, 180 or 270. Absent means 0, any other
value is `invalid_layout`. With 90 and 270 width and height change places, for the automatic grid as well. It travels in `LayoutBegin` and
`LayoutState`; the deck turns picture and touch when the layout takes effect. `Hello` and `Device` always carry the native size.

Who sets what: `layoutId` is a UUID that the app assigns when it stores a document without one, or with `default`.
`revision` is changed by the app only. The editor returns both as it got them.

## Keeping computer and deck in step
The layout lives on the deck (D-030), and several computers may edit the same deck. The app keeps next to each document:
`syncedRevision` (the last revision known to be equal on both sides, 0 = none) and `edited` / `sendRequested`. It decides when
`LayoutState` arrives, and after each user action:

| Deck says | Document here | App does |
|---|---|---|
| any layout with pages | none | reads the deck's layout back (*pull*) |
| `default` or empty | exists, never sent (`syncedRevision` 0) and not `sendRequested` | nothing; state `draft` |
| `default` or empty | exists, was sent before or `sendRequested` | sends it (the deck was erased) |
| same id, revision = `syncedRevision` | not `sendRequested` | nothing, except missing icons; `synced` or `draft` |
| same id, revision = `syncedRevision` | `sendRequested` | sends it |
| same id, other revision | not `edited` | pulls |
| same id, other revision | `edited` | `conflict`: asks the user |
| another id, not `default` | exists, never sent and not `edited` | pulls |
| another id, not `default` | exists, was sent before or `edited` | `conflict`: asks the user |

`sendRequested` counts as `edited` in the rows about another revision or id. `edited` is set by `layout.save` with different content and cleared when a send or pull succeeds. A document pulled from
`default` is stored with a new UUID, `syncedRevision` 0 and not `edited`.

**Send.** Revision = max(document, deck) + 1. `LayoutBegin`, every `LayoutPage`, `LayoutCommit`, each confirmed with `Ping` (LINK.md
rule 7). It succeeded when `LayoutState` with this id and revision arrives; that message is sent before the commit's `Pong`.
An `Error` with `in_reply_to` of one of these messages, or a lost link, fails it: the document stays `sendRequested` and
the app tries again on the next `LayoutState` (that is, after a reconnect) or when the user sends again, not in a loop and not on
`layout.save`. Edits saved during a send stay `edited`; `layout.send` during a send is remembered and runs after it.
After a commit of the same `layout_id` the deck stays on its open page if that still exists; another layout opens its start page.

**Icons.** After the commit the deck lists `missing_icons`. While that list holds an icon the app has and has not failed to send on
this link, it uploads the first such icon (chunks of at most 4 096 bytes, each confirmed as in rule 7) and waits for the
next `LayoutState`. The same happens after a reconnect, so an interrupted upload finishes by itself. An icon answered with
`Error` is not retried on this link. A missing icon is not an error for the user's work: the tile shows its label until then.

**Pull.** `LayoutPageRequest` for index 0 to `page_count` - 1, one at a time; then `IconRequest` for each uploaded icon the
app does not have, chunk by chunk. `BAD_LAYOUT` (it changed meanwhile) restarts from the next `LayoutState`. The document is stored only when all pages
are there; icons may follow. No answer within 15 s ends the pull as failed.

Only one send or pull per deck runs at a time, on one link: if the best link changes, it fails and starts again with the
`LayoutState` that the deck sends on the new link. With a protocol mismatch (LINK.md rule 4) nothing is sent or read.

## Icons
Two kinds of `icon_id`:
- `sym:<name>` — built into the firmware (D-036), drawn in one colour. The names are in `firmware/src/ui/deck_ui.c`.
- `i-<20 hex digits>` — uploaded: the first 10 bytes of the SHA-256 of the icon file, lower case. The id names the content, so
  an icon never changes, is stored once and can be checked by everyone who receives it.

Any other non-empty id is treated as missing and never listed in `missing_icons`.

**Icon file** (all numbers little-endian):

| Offset | Size | |
|---|---|---|
| 0 | 4 | `DPI1` |
| 4 | 2 | width, 1 to 128 |
| 6 | 2 | height, 1 to 128 |
| 8 | 2 | colours n, 1 to 256 |
| 10 | 2 | 0 |
| 12 | 4 n | palette: blue, green, red, alpha (not premultiplied) |
| 12 + 4 n | width x height | one palette index (< n) per pixel, rows from the top |

A file of another length, or with an index outside the palette, is refused (`BAD_ICON_CHUNK` from the deck). 256 colours with
alpha are enough for icons, need a third of the memory of 16-bit colour with alpha, and a tile's background comes from `bg_color`, not from the icon. Golden examples, good and bad: `tests/icons/` (written by `scripts/gen-icon-vectors.mjs`).

**Size.** The editor fits the picture into a square by screen class: 32 px (small), 48 px (medium), 80 px (large). The deck
shows an icon at its own size, or scaled down (never up) to the room the tile has. It gives an uploaded icon the same place and
priority as a built-in one. The deck deletes icons that the active layout does not use when a new layout takes effect.
A deck without room answers `STORAGE_FULL` and keeps running.

## Bridge: editor <-> app
Text messages, each one JSON object. Editor to app: `window.webkit.messageHandlers.deckpult.postMessage(text)` (macOS),
`window.chrome.webview.postMessage(text)` (Windows). App to editor: the app calls `window.deckpultReceive(text)` (macOS) or posts a web message
(Windows).

    request   {"id": 7, "method": "layout.get", "params": {"deviceId": "dp-..."}}      editor -> app
    response  {"id": 7, "result": {...}}  or  {"id": 7, "error": {"code": "not_found"}}  app -> editor
    event     {"event": "devices.changed", "params": {...}}                             app -> editor

Requests are answered in any order. Events sent before `app.info` was answered are dropped: the editor asks for the state first.
Error codes: `bad_request`, `unknown_method`, `not_found`, `invalid_layout`, `invalid_icon`, `storage`, `busy`.
An error may carry `detail` (English, for logs). The editor shows it only for `invalid_layout` when it finds no problem itself.
A tile without `colSpan` or `rowSpan` takes one cell: the app fills in 1 wherever it reads pages.

| Method | Params | Result |
|---|---|---|
| `app.info` | – | `{platform: "macos" or "windows", appVersion, language}` (`language`: en, de or uk) |
| `devices.list` | – | `{devices: [Device], selected: deviceId or null}` |
| `device.rename` | `deviceId, name` (1 to 40 characters after trimming; empty = back to the default name) | `{}` |
| `device.forget` | `deviceId` | `{}` — deletes document, name and Wi-Fi key; `busy` while the deck is connected |
| `tiles.get` | `deviceId` | `{tiles: [LiveTile]}`; from then on `tiles.changed` comes for this deck only |
| `layout.get` | `deviceId` | `{layout: document or null, sync: Sync}` |
| `layout.save` | `deviceId, layout` | `{layout}` — stored, not sent. Unknown fields: `invalid_layout` |
| `layout.send` | `deviceId` | `{}` — requested; progress comes as events. Not connected: sent on the next connection. `busy` during a conflict |
| `layout.resolve` | `deviceId, keep: "computer" or "deck"` | `{}` — ends a conflict by a send or a pull; not connected: done on the next connection. Without a conflict: the same |
| `icon.put` | `data` (base64 of an icon file) | `{iconId}` |
| `icon.get` | `iconId` | `{data}` |
| `apps.approval` | `app` (path, bundle id or name) | `{needed, approved}` — whether opening it needs approval here (D-034, [PLUGINS.md](PLUGINS.md)). On Windows `app` is a full path to an `.exe` or `.lnk`, or the id or name of an application from `apps.list` |
| `apps.approve`, `apps.revoke` | `app` | `{needed, approved}` |
| `plugins.list` | – | `{plugins, connected, problem}` (`problem`: null, `node_missing`, `host_missing` or `crashed`) |
| `plugins.getSettings` | `pluginId` | `{settings}`, without private fields (`_…`, [PLUGINS.md](PLUGINS.md)) |
| `plugins.saveSettings` | `pluginId, settings` (fields left out stay) | `{settings}` |

| Event | Params |
|---|---|
| `devices.changed` | `{devices}` |
| `tiles.changed` | `{deviceId, tiles}`: all live values of the deck, not only the changed ones; several changes in a row are one event |
| `device.select` | `{deviceId}` — the user chose a deck in the app's menu |
| `home.open` | `{}` — the user chose "Smart home" in the app (macOS) |
| `presets.open` | `{}` — the setup guide offers the ready-made pages for the selected deck (macOS) |
| `layout.changed` | `{deviceId, layout}` — replaced by a pull |
| `sync.changed` | `{deviceId, sync: Sync}` |

```
Device {deviceId, name, boardId, width, height, shape: "rect" or "round", usbHid, ble, wifi, connected,
        link: "usb" or "bluetooth" or "wifi" or null, firmwareVersion, firmwareMismatch, light, sync: Sync}
Sync   {state: "none" | "draft" | "pending" | "sending" | "pulling" | "synced" | "conflict" | "failed",
        progress: 0..1 or null,
        error: null or "link" | "rejected" | "storage_full" | "timeout"}
```
`LiveTile`: what the computer shows on a tile now, over the layout's own look: `{pageId, keyId, label?, valueText?, progress?,
bgColor?, iconId?, on?}`; a missing field was never sent. The list is empty while the deck is not connected and after a new
layout, until the values come again. An app without `tiles.get` (Windows) answers `unknown_method`: the preview shows no values.

`light`: the deck shows light colours (D-058), the preview too; missing (Windows app) = dark. A change comes as `devices.changed`.
The default name of a deck is "DeckPult " + the last 4 digits of its id in upper case. Icon uploads do not change `state`.
`none`: no document and nothing to read yet. `draft`: stored here, not on the deck. `pending`: will be sent when the deck is
connected. `failed`: the last send or pull failed (`error` says why) and waits for a reconnect or the user.
`devices` holds every deck the app knows, connected or not; the app remembers the data of `Hello`.

**Saving.** The editor calls `layout.save` about half a second after the last change and before `layout.send`, so closing the
window loses nothing. Another 0.7 s later it calls `layout.send` on its own (D-093), so the deck follows the editor.
It does not while the layout has errors or a conflict waits, and during a transfer it waits for the end. Changes from before the editor
was opened wait for the next change or for the "Send to deck" button, which shows only while something waits.

## App side
- Files under the app's data folder (`~/Library/Application Support/DeckPult`, `%APPDATA%\DeckPult`): `decks/<device_id>.json` (document, name, last
  `Hello`, sync fields) and `icons/<icon_id>.dpi`. Written to a temporary file and renamed. A file that cannot be read is renamed to
  `*.bad` and reported in the log, never overwritten. Icons that no document uses are deleted at start.
- `device_id` and `icon_id` are checked against their exact form before they become part of a path.
- The editor's files come from the app itself under a custom origin (`deckpult://editor/` with a `WKURLSchemeHandler`, `https://editor.deckpult.invalid/` with
  `SetVirtualHostNameToFolderMapping`), never from a server. The app accepts messages only from that origin's main frame, refuses every other
  navigation and new window, and allows no network access (CSP in `index.html`). Developer tools are off in release builds.
- `DECKPULT_EDITOR_URL` (debug builds only, `http://localhost:<port>` or `http://127.0.0.1:<port>` only) loads the editor from Vite's dev server instead.
- The build takes the editor from `editor/dist`. If it is not built, the app still builds and its editor window says so.
- A window close never loses data (see "Saving"). One editor window; the menu opens it, with the chosen deck selected.

## Editor side
- Phase 3 edits: pages (add, rename, reorder, delete, grid, mode, start page), tiles (add, move, resize, delete, label, icon,
  colour), hotkey, text and media actions in sequence with delays, folders and back, two-state toggles of these. Tiles for apps, URLs,
  scripts, widgets and encoders arrive in Phase 4; the editor keeps such tiles unchanged and shows them as not editable.
- Building by dragging: actions from the list on the right onto a cell (a new tile) or a tile (replaces what it does, with undo); tiles to
  another cell, where the others make way by the shortest path (`makeWay` in `model/commands.ts`: first into the place left, so two of a
  size swap); onto a page in the list or the middle of a folder tile. Resting there for 0.7 s opens the page. What the computer does for a
  key moves along (`actions.save`), and undo takes both back. Escape cancels.
- "Copy from another deck" copies pages and re-flows tiles that do not fit the new grid, in reading order, onto further pages.
- The preview draws the deck's real shape with the geometry of `firmware/src/ui/deck_ui.c`. `tests/ui-geometry/` holds tile
  rectangles written by the simulator; the editor's tests compare against them.
- Without an app (plain browser) it runs on a built-in mock app with one deck of each Tier 1 board: for development and tests.
- A board without USB keyboard gets the note "USB keyboard is not available on this board" (golden rule 5).
