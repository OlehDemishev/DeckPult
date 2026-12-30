// @vitest-environment happy-dom
import { expect, test } from "vitest";
import type { LiveTile } from "../bridge/types";
import { Editor } from "./editor.svelte";

const wait = (ms = 20) => new Promise((r) => setTimeout(r, ms));
const clock = { kind: "plugin", pluginId: "system-media", actionId: "clock", params: {} } as const;

test("live values of the shown deck reach its tiles, only those with an action", async () => {
  const ed = new Editor();
  await ed.init({ language: "en" });
  const mock = ed.mock!;
  mock.latency = 0;
  await wait(200);
  const [first, second] = ed.devices;
  const at = (keyId: string, valueText: string): LiveTile => ({ pageId: "p", keyId, valueText });
  ed.hostActions = { ...ed.hostActions, bindings: { "p/a": clock } };

  mock.setTileValues(first!.deviceId, [at("a", "10:09"), at("b", "x")]);
  await wait();
  expect(ed.liveTile("p", "a")?.valueText).toBe("10:09");
  expect(ed.liveTile("p", "b")).toBeNull();

  mock.setTileValues(second!.deviceId, [at("a", "other deck")]);
  await wait();
  expect(ed.liveTile("p", "a")?.valueText).toBe("10:09");

  mock.hostActions.set(second!.deviceId, { format: 1, bindings: { "p/a": clock }, appRules: [], autoSwitchEnabled: true });
  await ed.selectDevice(second!.deviceId);
  await wait();
  expect(ed.liveTile("p", "a")?.valueText).toBe("other deck");

  mock.setTileValues(second!.deviceId, []);
  await wait();
  expect(ed.liveTile("p", "a")).toBeNull();
});
