// @vitest-environment happy-dom
import { expect, test, vi } from "vitest";
import type { Bridge } from "../bridge/client";
import { BridgeError } from "../bridge/types";
import { Editor } from "./editor.svelte";

test("a refused layout says why when the editor sees no problem itself", async () => {
  const ed = new Editor();
  await ed.init({ platform: "macos", language: "en" });
  const { bridge } = ed as unknown as { bridge: Bridge };
  await expect.poll(() => ed.doc?.pages.length).toBeGreaterThan(0);
  const request = bridge.request.bind(bridge);
  vi.spyOn(bridge, "request").mockImplementation(((method: "layout.save", params: never) =>
    method === "layout.save"
      ? Promise.reject(new BridgeError("invalid_layout", "page lamp-1, tile on: span 0x0"))
      : request(method, params)) as typeof bridge.request);
  ed.addPage();
  await expect.poll(() => ed.saveError).toBe("DeckPult refused the layout: page lamp-1, tile on: span 0x0");
});
