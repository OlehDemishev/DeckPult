# editor/
The layout editor: Svelte 5 + strict TypeScript. Runs inside WKWebView (macOS 14+) and WebView2 (Windows) and talks to
the app through the bridge of [`docs/EDITOR.md`](../docs/EDITOR.md) (the binding contract). In a plain browser it runs
against a built-in mock app. Owner: Gemini.

## What it does

- **Left:** the decks this computer knows (name, link, sync state; rename, forget, copy from another deck) and the pages
  of the open deck (add, rename, reorder by drag or Alt+↑/↓, duplicate, delete, start page).
- **Middle:** the deck in its true shape and proportions, drawn with the firmware's own geometry and fonts. Grid pages:
  click to select, drag to move (dashed outline = drop target, the other tiles make way, red = not possible; onto a page or a folder moves it there), drag the corner to
  resize, click an empty cell to add. Ring, carousel and single-tile pages are shown in their own look; there a tile is
  dragged onto another to change the order. Double-click (or Enter) opens a folder; "Back" returns.
  Keyboard: arrows move the focus, Alt+arrows move the tile, Alt+Shift+arrows resize it, Delete removes it.
- **Right:** the selected tile (label, icon, colour, action) or the page (name, layout mode, grid, start page), and the
  problems that block sending.
- **Actions:** hotkey (recorded by pressing it, stored as HID usages of `KeyboardEvent.code`; modifiers shown as ⌃⌥⇧⌘ on
  macOS and Ctrl/Alt/Shift/Win on Windows; keys the system swallows can be put together by hand), text (typed by the
  deck as a US keyboard; other characters are flagged), media keys, sequences with delays, folder / back, and toggles
  with their own look and actions for "on". Tiles of kinds the editor does not know (apps, widgets, …) or with unknown
  fields are kept byte for byte and shown locked: they can be moved or deleted only.
- **Icons:** the deck's built-in symbols, the bundled Lucide library (lazy chunk), or own pictures (PNG, JPEG, WebP, SVG;
  button or drag and drop). Pictures are trimmed, fitted to 32/48/80 px by screen class, downscaled by area, quantised to
  ≤ 256 colours with alpha and encoded as DPI1, then sent with `icon.put`. SVG is only ever drawn through an `<img>`
  (never put into the page), so its scripts and links do not run.
- **Editing:** undo/redo (⌘Z / ⇧⌘Z, Ctrl+Z / Ctrl+Y), copy, cut, paste, duplicate (⌘D), autosave 500 ms after a change and
  before every send, changes sent on their own about a second after the last one, "Send to deck" (⌘↩) for what waits, progress from `sync.changed`, a conflict dialog, plain-language errors.
  All limits of EDITOR.md are checked as the user types (labels and names in UTF-8 bytes, page envelope size in bytes).

## Structure

| Path | What |
|---|---|
| `src/lib/geometry/` | Port of `firmware/src/ui/deck_ui.c` layout and LVGL label wrapping; `font-metrics.json` is generated from the firmware fonts by `scripts/gen-font-metrics.mjs` |
| `src/lib/model/` | Layout document, edits as pure functions, validation, protobuf size, re-flow for "copy from another deck" |
| `src/lib/hid/` | Key positions ⇄ HID usages, US-keyboard text check |
| `src/lib/icons/` | DPI1 encode/decode, SHA-256, quantiser, resize, picture conversion, built-in symbols, Lucide search |
| `src/lib/bridge/` | Bridge client (WKWebView and WebView2 transports) and the mock app with one deck per Tier 1 board |
| `src/lib/store/` | Editor state (Svelte runes), autosave |
| `src/components/` | Thin UI components |

Pure logic lives in plain `.ts` files with vitest tests; components only wire it up.

## Commands (Node 22, npm)

```sh
cd editor
npm ci            # exact versions from package-lock.json
npm run dev       # dev server with the mock app (http://localhost:5173)
npm run check     # font metrics up to date + svelte-check (strict TypeScript), fails on warnings
npm test          # vitest: geometry against tests/ui-geometry, icons against tests/icons, sizes against
                  # tests/protocol-fixtures, model, bridge, mock, autosave
npm run build     # static files in dist/ with relative asset paths
npm run gen:fonts # regenerate src/lib/geometry/font-metrics.json after a firmware font change
```

CI (Ubuntu, Node 22): `npm ci && npm run check && npm test && npm run build`.

## Mock app

In a plain browser (no `window.webkit.messageHandlers.deckpult`, no `window.chrome.webview`) the editor talks to
`src/lib/bridge/mock.ts`: Studio (7″, USB, synced), Desk (3.5″, Bluetooth, conflict) and Round (1.28″, offline, draft).
The "Test app" panel at the bottom left connects and disconnects a deck, changes the layout "on the deck" (pull or
conflict) and makes the next send fail.

## Notes

- Content Security Policy (`index.html`): only the editor's own origin; images also from `blob:` and `data:`; no
  network, no frames, no forms. The dev server works with it.
- Strings: every UI text is in `../i18n/*.json` under `editor.`; the language comes from `app.info`.
- Fonts: the preview uses Inter SemiBold and Phosphor Fill, the deck's own fonts (firmware/src/ui/fonts), so tiles look
  like the device. Licences are in `public/licenses/` and are shipped in `dist/licenses/`.
- `dist/` must be served from an origin (WebView2 `SetVirtualHostNameToFolderMapping`, WKWebView `WKURLSchemeHandler`);
  Chromium refuses module scripts from `file://`.

## Dependencies (all dev; the build ships Svelte's runtime (MIT), the fonts and the Lucide icon data)

| Package | Version | Licence |
|---|---|---|
| svelte | 5.61.1 | MIT |
| @sveltejs/vite-plugin-svelte | 7.3.3 | MIT |
| vite | 8.4.4 | MIT (pulls in lightningcss, MPL-2.0) |
| svelte-check | 4.8.1 | MIT |
| @tsconfig/svelte | 5.0.9 | MIT |
| typescript | 6.0.3 | Apache-2.0 |
| vitest | 5.1.2 | MIT |
| lucide-static | 1.94.0 | ISC (parts from Feather: MIT) — shipped: icon data |
| @fontsource/inter | 5.3.2 | OFL-1.1 — shipped: 3 woff2 files |
| @phosphor-icons/web | 2.1.1 | MIT — shipped: 1 woff2 file |

All are GPL-3.0 compatible.
