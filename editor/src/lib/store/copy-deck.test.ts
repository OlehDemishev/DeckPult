// @vitest-environment happy-dom
import { expect, test } from "vitest";
import type { Bridge } from "../bridge/client";
import type { HostActionsConfig } from "../bridge/types";
import { Editor } from "./editor.svelte";

test("a copied deck's keys do the same; undo and redo take pages and actions together", async () => {
  const ed = new Editor();
  await ed.init({ platform: "macos", language: "en" });
  const { bridge } = ed as unknown as { bridge: Bridge };
  const withLayout = [];
  for (const d of ed.devices) {
    const { layout } = await bridge.request("layout.get", { deviceId: d.deviceId });
    if (layout?.pages.some((p) => p.tiles?.length)) withLayout.push({ id: d.deviceId, layout });
  }
  const [from, to] = withLayout;
  if (!from || !to) throw new Error("the mock needs two decks with a layout");
  const page = from.layout.pages.find((p) => p.tiles?.length)!;
  const key = `${page.pageId}/${page.tiles![0]!.keyId}`;
  const config = (command: string, k: string, pageId: string): HostActionsConfig => ({
    format: 1,
    bindings: { [k]: { kind: "shell", command } },
    appRules: [{ id: "r", app: "com.example", pageId, enabled: true }],
    autoSwitchEnabled: true,
  });
  await bridge.request("actions.save", { deviceId: from.id, config: config("new", key, page.pageId!) });
  const own = config("old", "own/key", to.layout.pages[0]!.pageId!);
  await bridge.request("actions.save", { deviceId: to.id, config: own });
  const saved = async (deviceId: string) => (await bridge.request("actions.get", { deviceId })).config;

  await ed.selectDevice(from.id); // so that the next line opens the other one anew, whichever was open
  await ed.selectDevice(to.id);
  await expect.poll(() => Object.keys(ed.hostActions.bindings)).toEqual(["own/key"]);
  const copy = (await ed.copyPreview(from.id))!;
  expect((await saved(to.id)).bindings).toEqual(own.bindings); // a preview changes nothing
  await ed.copyDeck(copy);
  const after = await saved(to.id);
  expect(Object.values(after.bindings)).toEqual([{ kind: "shell", command: "new" }]);
  expect(after.appRules).toHaveLength(1);
  expect(ed.doc!.pages.some((p) => p.pageId === after.appRules[0]!.pageId)).toBe(true);

  ed.undo();
  await expect.poll(() => saved(to.id)).toEqual(own);
  ed.redo();
  await expect.poll(() => saved(to.id)).toEqual(after);
  expect((await saved(from.id)).bindings[key]).toEqual({ kind: "shell", command: "new" }); // the source stays as it was
});
