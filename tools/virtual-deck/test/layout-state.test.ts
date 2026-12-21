// LayoutState, icon upload and reading layouts and icons back (docs/EDITOR.md).
import { create } from "@bufbuild/protobuf";
import { readdirSync, readFileSync } from "node:fs";
import { afterEach, describe, expect, it } from "vitest";
import { checkIcon, ICON_CHUNK_BYTES, iconIdOf } from "../src/icon.js";
import {
  ErrorCode,
  IconChunkSchema,
  IconRequestSchema,
  LayoutPageRequestSchema,
  PageSchema,
  TileKind,
  Transport,
  VirtualDeck,
} from "../src/index.js";
import { loadBoard } from "../src/node/cli.js";
import { MockHost } from "../src/node/mock-host.js";

const dir = new URL("../../../tests/icons/", import.meta.url);
const read = (path: string) => new Uint8Array(readFileSync(new URL(path, dir)));
const good = readdirSync(new URL("good/", dir)).map((name) => ({ id: name.slice(0, 22), file: read(`good/${name}`) }));
const bad = readdirSync(new URL("bad/", dir)).map((name) => ({ name, id: name.slice(0, 22), file: read(`bad/${name}`) }));
const big = good.find((i) => i.file.length > 3 * ICON_CHUNK_BYTES)!;
const small = good.find((i) => i.file.length < ICON_CHUNK_BYTES)!;

let host: MockHost;
let deck: VirtualDeck;
afterEach(async () => {
  await deck?.close();
  await host?.close();
});

async function start(options: { iconSpace?: number } = {}): Promise<void> {
  host = await MockHost.start({ insecure: true });
  deck = new VirtualDeck({ board: loadBoard("lcdwiki-es3c35p"), insecure: true, ...options });
  await deck.connect(host.url);
}

/** Two pages: the first uses `icons` (twice) and a built-in icon, the second is a folder target. */
function layout(revision: number, icons: string[]) {
  const tile = (keyId: string, iconId: string) => ({ keyId, colSpan: 1, rowSpan: 1, kind: TileKind.HID, iconId });
  const tiles = [tile("sym", "sym:play"), tile("odd", "other"), ...icons.flatMap((id, i) => [tile(`a${i}`, id), tile(`b${i}`, id)])];
  return {
    layoutId: "0b0c6c7e-6f0e-4a6e-9a6b-0f6f2a1f4d55",
    revision,
    startPageId: "home",
    rotation: 90,
    pages: [create(PageSchema, { pageId: "home", tiles }), create(PageSchema, { pageId: "two", name: "Zwei" })],
  };
}
const state = async () => (await host.take("layoutState")).body.value;
const expectError = async (code: ErrorCode) => expect((await host.take("error")).body.value.code).toBe(code);

describe("golden icons", () => {
  it.each(good)("accepts $id", ({ id, file }) => {
    expect(iconIdOf(file)).toBe(id);
    expect(checkIcon(id, file)).toBeUndefined();
  });
  it.each(bad)("refuses $name", ({ id, file }) => expect(checkIcon(id, file)).toBeDefined());
});

describe("LayoutState", () => {
  it("says that there is no layout, then what a layout misses until its icons arrive", async () => {
    await start();
    expect(await state()).toMatchObject({ layoutId: "", revision: 0, pageCount: 0, missingIcons: [] });
    await host.sendLayout(layout(3, [big.id, small.id]));
    expect(await state()).toMatchObject({ revision: 3, pageCount: 2, startPageId: "home", rotation: 90, missingIcons: [big.id, small.id] });
    await host.sendIcon(big.id, big.file);
    expect((await state()).missingIcons).toEqual([small.id]);
    await host.sendIcon(small.id, small.file);
    expect((await state()).missingIcons).toEqual([]);
    expect(deck.icons.get(big.id)).toEqual(big.file);
  });

  it("is the first answer to a commit, before the Pong", async () => {
    await start();
    await host.sendLayout(layout(1, [])); // resolves on the first envelope that acknowledges the commit
    expect(host.received.at(-1)!.body).toMatchObject({ case: "layoutState", value: { revision: 1 } });
  });

  it("keeps icons the next layout still uses and drops the others", async () => {
    await start();
    await host.sendLayout(layout(1, [big.id, small.id]));
    await host.sendIcon(big.id, big.file);
    await host.sendIcon(small.id, small.file);
    await host.sendLayout(layout(2, [small.id]));
    expect([...deck.icons.keys()]).toEqual([small.id]);
  });

  it("is sent again on the next best link when the best one is lost", async () => {
    await start();
    await state();
    const usb = { push: (_: Uint8Array) => {} };
    const attached = deck.attachUsb((bytes) => usb.push(bytes));
    usb.push = host.attachUsb((bytes) => attached.push(bytes)).push;
    await host.waitForLink(Transport.USB);
    await state(); // after the HelloAck over USB
    attached.detach();
    await state(); // again over Wi-Fi
  });

  it("is not sent for a layout that was refused", async () => {
    await start();
    await state();
    await host.sendLayout({ ...layout(1, []), startPageId: "nope" });
    await expectError(ErrorCode.BAD_LAYOUT);
    expect(host.pending()).not.toContain("layoutState");
  });
});

describe("icon upload errors", () => {
  const chunk = (iconId: string, offset: number, totalSize: number, data: Uint8Array) =>
    host.send({ case: "iconChunk", value: create(IconChunkSchema, { iconId, offset, totalSize, data }) });

  it("refuses gaps, empty and oversized chunks, other ids and damaged files", async () => {
    await start();
    const { id, file } = big;
    chunk(id, 0, file.length, file.slice(0, 100));
    chunk(id, 200, file.length, file.slice(200, 300));
    await expectError(ErrorCode.BAD_ICON_CHUNK);
    chunk(id, 0, file.length, new Uint8Array());
    await expectError(ErrorCode.BAD_ICON_CHUNK);
    chunk(id, 0, file.length, file.slice(0, ICON_CHUNK_BYTES + 1));
    await expectError(ErrorCode.BAD_ICON_CHUNK);
    chunk(id, 0, 0xffffffff, file.slice(0, 100)); // must not allocate 4 GB
    await expectError(ErrorCode.BAD_ICON_CHUNK);
    chunk("sym:play", 0, small.file.length, small.file);
    await expectError(ErrorCode.BAD_ICON_CHUNK);
    for (const { id, file } of bad) {
      chunk(id, 0, file.length, file.slice(0, ICON_CHUNK_BYTES));
      await expectError(ErrorCode.BAD_ICON_CHUNK);
    }
    expect(deck.icons.size).toBe(0);
  });

  it("answers STORAGE_FULL when there is no room", async () => {
    await start({ iconSpace: small.file.length });
    await host.sendIcon(small.id, small.file);
    await host.sendIcon(big.id, big.file);
    await expectError(ErrorCode.STORAGE_FULL);
    expect([...deck.icons.keys()]).toEqual([small.id]);
  });
});

describe("reading back", () => {
  it("returns the same layout and icons", async () => {
    await start();
    await state();
    const sent = layout(7, [big.id]);
    await host.sendLayout(sent);
    await host.sendIcon(big.id, big.file);
    expect(await host.readLayout(await state())).toEqual(sent);
    expect(await host.readIcon(big.id)).toEqual(big.file);
  });

  it("answers a wrong index, revision, icon or offset with Error", async () => {
    await start();
    await host.sendLayout(layout(2, []));
    const page = (revision: number, index: number) =>
      host.send({ case: "layoutPageRequest", value: create(LayoutPageRequestSchema, { revision, index }) });
    page(2, 2);
    await expectError(ErrorCode.UNKNOWN_PAGE);
    page(1, 0);
    await expectError(ErrorCode.BAD_LAYOUT);
    host.send({ case: "iconRequest", value: create(IconRequestSchema, { iconId: small.id }) });
    await expectError(ErrorCode.UNKNOWN_ICON);
  });
});
