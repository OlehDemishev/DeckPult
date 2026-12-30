// What the pointer carries over the editor: a tile of the deck, or an action from the list. The preview and the page
// list say what is under the pointer; a drop goes to the editor. Listens on the window, because the page under the
// pointer changes on the way (a page or a folder opens when the pointer rests on it).
import type { HostAction } from "../bridge/types";
import type { PaletteItem } from "../model/palette";
import type { Tile } from "../model/types";
import type { Editor } from "./editor.svelte";

export interface Cargo {
  tile: Tile;
  binding: HostAction | null;
  /** Colours of tiles without one of their own follow the position in the list. */
  index: number;
  colSpan: number;
  rowSpan: number;
  /** Where in the tile the pointer holds it, 0 to 1. */
  gripX: number;
  gripY: number;
  /** A tile that is on the deck already. */
  from?: { pageId: string; keyId: string };
  /** An action from the list. */
  item?: PaletteItem;
}

export type Spot =
  | { kind: "cell"; col: number; row: number; ok: boolean }
  | { kind: "index"; index: number; ok: boolean }
  | { kind: "replace"; keyId: string; ok: boolean }
  | { kind: "folder"; keyId: string; pageId: string; ok: boolean }
  | { kind: "page"; pageId: string; ok: boolean };

const START_PX = 5;
/** Resting this long on a page in the list, or on a folder, opens it. */
export const OPEN_MS = 700;

const same = (a: Spot | null, b: Spot | null) => JSON.stringify(a) === JSON.stringify(b);

export class Carry {
  cargo = $state.raw<Cargo | null>(null);
  x = $state(0);
  y = $state(0);
  spot = $state.raw<Spot | null>(null);
  /** The preview: what is under a point of the window, null outside the deck. */
  surface: ((x: number, y: number, cargo: Cargo) => Spot | null) | null = null;
  /** The preview, just before a drop or a cancelled one changes the tiles: it lets them glide to their places. */
  settle: (() => void) | null = null;
  /** True until the click that ends a drag has passed. */
  justDropped = false;

  private stop: (() => void) | null = null;
  private opening: ReturnType<typeof setTimeout> | undefined;

  constructor(private readonly ed: Editor) {}

  /** Call on pointerdown; the drag starts once the pointer has moved a little. */
  arm(e: PointerEvent, take: () => Cargo | null) {
    if (e.button !== 0 || !this.ed.editable) return;
    this.cancel();
    const { clientX, clientY, pointerId } = e;
    const move = (m: PointerEvent) => {
      if (m.pointerId !== pointerId) return;
      if (!this.cargo) {
        if (Math.hypot(m.clientX - clientX, m.clientY - clientY) < START_PX) return;
        const cargo = take();
        if (!cargo) return this.end();
        this.cargo = cargo;
        document.documentElement.classList.add("carrying");
      }
      this.at(m.clientX, m.clientY);
    };
    const up = (u: PointerEvent) => {
      if (u.pointerId !== pointerId) return;
      if (this.cargo) {
        this.at(u.clientX, u.clientY);
        this.drop();
      } else this.end();
    };
    const key = (k: KeyboardEvent) => {
      if (k.key !== "Escape" || !this.cargo) return;
      k.preventDefault();
      k.stopPropagation();
      this.cancel();
    };
    const cancel = () => this.cancel();
    window.addEventListener("pointermove", move);
    window.addEventListener("pointerup", up);
    window.addEventListener("pointercancel", cancel);
    window.addEventListener("blur", cancel);
    window.addEventListener("keydown", key, true);
    this.stop = () => {
      window.removeEventListener("pointermove", move);
      window.removeEventListener("pointerup", up);
      window.removeEventListener("pointercancel", cancel);
      window.removeEventListener("blur", cancel);
      window.removeEventListener("keydown", key, true);
    };
  }

  private at(x: number, y: number) {
    const cargo = this.cargo;
    if (!cargo) return;
    this.x = x;
    this.y = y;
    const row = document.elementFromPoint?.(x, y)?.closest<HTMLElement>("[data-page-row]");
    const pageId = row?.dataset.pageRow;
    const next: Spot | null = pageId ? { kind: "page", pageId, ok: this.ed.canDropOnPage(cargo, pageId) } : (this.surface?.(x, y, cargo) ?? null);
    if (same(next, this.spot)) return;
    this.spot = next;
    clearTimeout(this.opening);
    if (next && next.ok && (next.kind === "page" || next.kind === "folder")) this.opening = setTimeout(() => this.open(next), OPEN_MS);
  }

  private open(spot: Extract<Spot, { kind: "page" | "folder" }>) {
    this.ed.openForDrop(spot);
    // The page has changed under a pointer that may not move again.
    this.spot = null;
    requestAnimationFrame(() => this.at(this.x, this.y));
  }

  private drop() {
    const { cargo, spot } = this;
    this.settle?.();
    this.end();
    if (cargo && spot?.ok) this.ed.drop(cargo, spot);
  }

  cancel() {
    if (this.cargo) this.settle?.();
    this.end();
  }

  private end() {
    clearTimeout(this.opening);
    this.stop?.();
    this.stop = null;
    if (this.cargo) {
      this.justDropped = true;
      setTimeout(() => (this.justDropped = false), 0);
    }
    this.cargo = null;
    this.spot = null;
    document.documentElement.classList.remove("carrying");
  }
}
