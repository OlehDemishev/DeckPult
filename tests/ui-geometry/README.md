# tests/ui-geometry/
Where the deck draws each tile, written by the simulator from the firmware's own UI code (`firmware/src/ui/deck_ui.c`).
The editor's preview (docs/EDITOR.md, "Editor side") is tested against these files, so a TypeScript port of the
geometry can be checked from a file alone, without the simulator.

One file per case and board: `<case>--<board id>.json`. The cases are the layouts in `simulator/tests/geometry/`:

| Case | Covers |
|---|---|
| `auto` | a page without mode, cols and rows: what the deck chooses (grid, or ring on the round board); a tile outside the smaller grids |
| `grid-3x2` | which parts show: icon and label, icon only, label only, a label on two lines, an unknown `sym:` id and a missing uploaded icon (both: label only) |
| `grid-5x3` | 2x1, 1x2 and 2x2 tiles, a 2x1 tile that does not fit (shown 1x1), a tile outside the grid (not shown), a page name too long for the status bar; pages with a 2x2 and a 1x1 grid |
| `grid-8x5` | the densest grids, 8x5 and 5x8 |
| `pictures` | uploaded icons (`tests/icons/good`, 1x1 to 128x128) in every mode: at their own size or scaled down to the room |
| `ring` | rings of 1, 4 and 8 tiles and one of 20 (more than fit: several ring pages) |
| `carousel` | cards, a two-line label |
| `single` | the single widget, with and without an icon |

## Format
```json
{
 "format": 1,
 "board": {"id": "lcdwiki-es3c35p", "width": 320, "height": 480, "shape": "rect", "screenClass": "medium"},
 "layout": {"layoutId": "...", "revision": 1, "startPageId": "...", "pages": [Page, ...]},
 "pages": [PageResult, ...]
}
```
- `layout.pages` are `deckpult.v0.Page` messages in canonical proto3 JSON (the form of docs/EDITOR.md's layout document).
- `pages` has one entry per page of the layout, in layout order; a ring with more tiles than fit has one entry per ring
  page, with `ringPage` (0, 1, ...).

PageResult:

| Field | |
|---|---|
| `pageId` | |
| `mode` | the mode after the deck's choice: `PAGE_MODE_GRID`, `PAGE_MODE_RING`, `PAGE_MODE_CAROUSEL`, `PAGE_MODE_SINGLE_WIDGET` |
| `cols`, `rows` | grid only: the grid after the deck's choice (0 = automatic) |
| `ringPages`, `ringCentre` | ring only: number of ring pages; the centre area with the page name, link icons and ring page dots |
| `ringPage` | ring with more than one ring page only: which one this entry shows |
| `statusBar` | `{rect, title, icons}` (page name on the left, link icons on the right), or `null` (round screens) |
| `tiles` | the tiles shown, in page order: `{keyId, rect, shape, icon, label}` |
| `hidden` | key ids of tiles not shown in this entry (outside the grid, beyond the single widget, on another ring page) |

Tile: `shape` is `rect` or `circle`; `icon` is the icon's rectangle or `null` (not shown: none, unknown, missing, or no
room); `label` is `{rect, lines}` (1 or 2 lines) or `null`. Value text and progress are live values from the computer
and never appear here.

Every rectangle is `{"x", "y", "w", "h"}` in screen pixels, (0, 0) at the top left, the same for round screens (whose
visible circle is inscribed in the square). Carousel cards are given as laid out before any swipe: the first card is
centred and the others follow to the right, partly or fully off screen.

Icon sizes are those of the built-in symbols (LVGL's Montserrat glyphs); labels are measured with the deck's fonts.
A port that measures text differently should compare tile rectangles exactly and parts with a small tolerance.

## Updating
After a change to the UI's geometry:
```sh
cmake --build simulator/build --target ui-geometry   # rewrites every file here
```
The tests `geometry_current_<case>_<board>` (ctest) fail while a file is out of date. New case: add a layout to
`simulator/tests/geometry/`, re-run CMake, then the target above.
