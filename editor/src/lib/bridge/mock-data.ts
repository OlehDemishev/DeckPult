// Sample layouts for the built-in mock app: one deck of each Tier 1 board (docs/EDITOR.md, "Editor side").
import type { LayoutDoc, Tile } from "../model/types";

const hotkey = (modifiers: number, ...keycodes: number[]) => ({ hotkey: modifiers ? { modifiers, keycodes } : { keycodes } });
const media = (m: string) => ({ media: `MEDIA_KEY_${m}` });
const tile = (keyId: string, col: number, row: number, extra: Partial<Tile>): Tile => {
  const t: Tile = { keyId, ...extra };
  if (col) t.col = col;
  if (row) t.row = row;
  t.colSpan = extra.colSpan ?? 1;
  t.rowSpan = extra.rowSpan ?? 1;
  return { ...t, ...extra, keyId };
};

export function studioLayout(iconId: string): LayoutDoc {
  return {
    format: 1,
    layoutId: "8d3f0b1e-2c55-4d0a-9a0e-6b1f0e5c7a21",
    revision: 7,
    startPageId: "home",
    pages: [
      {
        pageId: "home",
        name: "Studio",
        mode: "PAGE_MODE_GRID",
        cols: 5,
        rows: 3,
        tiles: [
          tile("search", 0, 0, { kind: "TILE_KIND_HID", label: "Search", iconId: "sym:keyboard", hidActions: [hotkey(8, 0x2c)] }),
          tile("prev", 1, 0, { kind: "TILE_KIND_HID", label: "Previous", iconId: "sym:prev", hidActions: [media("PREV")] }),
          tile("play", 2, 0, { kind: "TILE_KIND_HID", label: "Play/Pause", iconId: "sym:play", hidActions: [media("PLAY_PAUSE")], colSpan: 2 }),
          tile("next", 4, 0, { kind: "TILE_KIND_HID", label: "Next", iconId: "sym:next", hidActions: [media("NEXT")] }),
          tile("mute", 0, 1, {
            kind: "TILE_KIND_TOGGLE",
            label: "Mic on",
            iconId: "sym:audio",
            hidActions: [hotkey(8 | 2, 0x10)],
            toggleOn: { label: "Mic off", iconId: "sym:mute", bgColor: 0xd6453d, hidActions: [hotkey(8 | 2, 0x10)] },
          }),
          tile("sign", 1, 1, {
            kind: "TILE_KIND_HID",
            label: "Signature",
            iconId: "sym:edit",
            hidActions: [{ text: "Best regards,\nAlex" }],
          }),
          tile("shot", 2, 1, {
            kind: "TILE_KIND_HID",
            label: "Screenshot to clipboard",
            iconId: iconId,
            bgColor: 0x2b5797,
            hidActions: [hotkey(8 | 2 | 1, 0x21)],
          }),
          tile("apps", 3, 1, { kind: "TILE_KIND_FOLDER", label: "Volume", iconId: "sym:volume_max", targetPageId: "volume", rowSpan: 2 }),
          tile("zoom", 4, 1, { kind: "TILE_KIND_HOST", label: "Zoom", iconId: "sym:video", bgColor: 0x2d8cff }),
          tile("meet", 0, 2, {
            kind: "TILE_KIND_HID",
            label: "Meeting notes",
            iconId: "sym:file",
            hidActions: [hotkey(8, 0x2c), { text: "Notes" }, hotkey(0, 0x28)],
            delaysMs: [300, 200, 0],
          }),
          tile("cpu", 1, 2, { kind: "TILE_KIND_WIDGET", label: "CPU", iconId: "sym:charge" }),
        ],
      },
      {
        pageId: "volume",
        name: "Volume",
        tiles: [
          tile("down", 0, 0, { kind: "TILE_KIND_HID", label: "Volume down", iconId: "sym:volume_mid", hidActions: [media("VOLUME_DOWN")] }),
          tile("mute", 1, 0, { kind: "TILE_KIND_HID", label: "Mute", iconId: "sym:mute", hidActions: [media("MUTE")] }),
          tile("up", 2, 0, { kind: "TILE_KIND_HID", label: "Volume up", iconId: "sym:volume_max", hidActions: [media("VOLUME_UP")] }),
          tile("back", 4, 2, { kind: "TILE_KIND_FOLDER", label: "Back", iconId: "sym:left" }),
        ],
      },
      { pageId: "code", name: "Code", tiles: [] },
    ],
  };
}

export function deskLayout(): LayoutDoc {
  return {
    format: 1,
    layoutId: "1f7a3c52-9e0b-4b8e-8f3d-2a6c5d4e3b10",
    revision: 3,
    startPageId: "main",
    pages: [
      {
        pageId: "main",
        name: "Desk",
        tiles: [
          tile("copy", 0, 0, { kind: "TILE_KIND_HID", label: "Copy", iconId: "sym:copy", hidActions: [hotkey(8, 0x06)] }),
          tile("paste", 1, 0, { kind: "TILE_KIND_HID", label: "Paste", iconId: "sym:paste", hidActions: [hotkey(8, 0x19)] }),
          tile("cut", 2, 0, { kind: "TILE_KIND_HID", label: "Cut", iconId: "sym:cut", hidActions: [hotkey(8, 0x1b)] }),
          tile("undo", 0, 1, { kind: "TILE_KIND_HID", label: "Undo", iconId: "sym:loop", hidActions: [hotkey(8, 0x1d)] }),
          tile("save", 1, 1, { kind: "TILE_KIND_HID", label: "Save", iconId: "sym:save", bgColor: 0x2e9d5b, hidActions: [hotkey(8, 0x16)] }),
          tile("lock", 2, 1, { kind: "TILE_KIND_HID", label: "Lock screen", iconId: "sym:power", hidActions: [hotkey(8 | 1, 0x14)] }),
        ],
      },
    ],
  };
}

/** The same deck as edited "on another computer": what the deck holds while this computer's copy differs. */
export function deskOnDeck(): LayoutDoc {
  const doc = deskLayout();
  doc.revision = 5;
  doc.pages[0]!.name = "Desk (laptop)";
  doc.pages[0]!.tiles = doc.pages[0]!.tiles!.slice(0, 4);
  return doc;
}

export function roundLayout(): LayoutDoc {
  return {
    format: 1,
    revision: 0,
    startPageId: "ring",
    pages: [
      {
        pageId: "ring",
        name: "Media",
        tiles: [
          tile("play", 0, 0, { kind: "TILE_KIND_HID", label: "Play", iconId: "sym:play", hidActions: [media("PLAY_PAUSE")] }),
          tile("next", 1, 0, { kind: "TILE_KIND_HID", label: "Next", iconId: "sym:next", hidActions: [media("NEXT")] }),
          tile("up", 2, 0, { kind: "TILE_KIND_HID", label: "Louder", iconId: "sym:volume_max", hidActions: [media("VOLUME_UP")] }),
          tile("down", 0, 1, { kind: "TILE_KIND_HID", label: "Quieter", iconId: "sym:volume_mid", hidActions: [media("VOLUME_DOWN")] }),
          tile("prev", 1, 1, { kind: "TILE_KIND_HID", label: "Previous", iconId: "sym:prev", hidActions: [media("PREV")] }),
          tile("more", 2, 1, { kind: "TILE_KIND_FOLDER", label: "More", iconId: "sym:list", targetPageId: "more" }),
        ],
      },
      {
        pageId: "more",
        name: "More",
        mode: "PAGE_MODE_CAROUSEL",
        tiles: [
          tile("hello", 0, 0, { kind: "TILE_KIND_HID", label: "Say hello", iconId: "sym:envelope", hidActions: [{ text: "Hello!" }] }),
          tile("back", 1, 0, { kind: "TILE_KIND_FOLDER", label: "Back", iconId: "sym:left" }),
        ],
      },
    ],
  };
}
