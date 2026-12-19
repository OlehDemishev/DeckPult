// The Matter controller against simulated devices: pairing, encryption and commands are the real protocol, only the
// network exists in memory. Nothing is sent to the network of the computer.
import { afterEach, expect, test } from "vitest";
import type { MatterControllerOptions, MatterState } from "../src/matter.js";
import { createMatterController } from "../src/matter-controller.js";
import { simulatedDevice, simulatedNetwork, simulatedSensor } from "./matter-device.js";

let cleanup: Array<() => unknown> = [];
afterEach(async () => {
  for (const c of cleanup.reverse()) await c();
  cleanup = [];
});

function site() {
  const net = simulatedNetwork();
  const changes: Array<[string, number, MatterState]> = [];
  const saved = { data: undefined as string | undefined };
  return {
    net,
    saved,
    changes,
    async device(...[index, ...rest]: [number, string, ("plug" | "lamp")?, number?]) {
      const d = await simulatedDevice(net.device(index), ...rest);
      cleanup.push(d.close);
      return d;
    },
    async controller(options: Partial<MatterControllerOptions> = {}) {
      const c = await createMatterController({
        data: saved.data,
        save: (d) => (saved.data = d),
        onChange: (...change) => changes.push(change),
        network: net.deckpult(),
        ...options,
      });
      let open = true;
      const close = async () => { if (open) { open = false; await c.close(); } };
      cleanup.push(close);
      return { ...c, close };
    },
  };
}

async function eventually(ok: () => boolean) {
  for (let i = 0; i < 500 && !ok(); i++) await new Promise((r) => setTimeout(r, 10));
  expect(ok()).toBe(true);
}

test("adds a plug by its 11 digits, switches it and hears of its own button", async () => {
  const s = site();
  const plug = await s.device(1, "Desk plug");
  const c = await s.controller();
  expect(await c.commission(plug.codes.manualPairingCode.replace(/^(\d{4})(\d{3})/, "$1-$2-")))
    .toEqual([{ nodeId: "1", endpoint: 1, name: "Desk plug", dimmable: false }]);
  expect(await c.toggle("1", 1)).toEqual({ on: true });
  expect(plug.isOn()).toBe(true);
  // Every press counts, also when they come faster than the device reports.
  await Promise.all([c.toggle("1", 1), c.toggle("1", 1), c.toggle("1", 1)]);
  expect(plug.isOn()).toBe(false);

  await plug.press(true);
  await eventually(() => c.state("1", 1).on);
  expect(s.changes.at(-1)).toEqual(["1", 1, { on: true }]);
});

test("adds a lamp by its QR code and dims it; only the device with that code is added", async () => {
  const s = site();
  const other = await s.device(1, "Other lamp", "lamp", 100);
  const lamp = await s.device(2, "Lamp", "lamp", 2200);
  const c = await s.controller();
  expect(await c.commission(lamp.codes.qrPairingCode)).toMatchObject([{ name: "Lamp", dimmable: true }]);
  expect(other.fabrics()).toBe(0);
  expect(await c.setLevel("1", 1, 40)).toEqual({ on: true, percent: 40 });
  expect([lamp.isOn(), lamp.level()]).toEqual([true, 102]);
  expect((await c.setLevel("1", 1, 0)).on).toBe(false);
  expect(lamp.isOn()).toBe(false);
});

test("knows its devices after a restart, also when it could not close", async () => {
  const s = site();
  const plug = await s.device(1, "Plug");
  const first = await s.controller();
  await first.commission(plug.codes.manualPairingCode);
  const afterPairing = s.saved.data;
  await first.close();

  const second = await s.controller();
  expect(second.devices().map((d) => d.name)).toEqual(["Plug"]);
  expect(await second.toggle("1", 1)).toEqual({ on: true });
  await second.close();

  // As if the computer had lost power right after pairing.
  const third = await s.controller({ data: afterPairing });
  await eventually(() => third.devices().length === 1);
  expect(await third.toggle("1", 1)).toEqual({ on: false });
});

test("removes a device, one that does not answer any more too", async () => {
  const s = site();
  const plug = await s.device(1, "Plug");
  const gone = await s.device(2, "Gone", "plug", 77);
  const c = await s.controller({ commandTimeoutMs: 400 });
  await c.commission(plug.codes.manualPairingCode);
  await c.commission(gone.codes.manualPairingCode);
  await c.remove("1");
  expect(plug.fabrics()).toBe(0);
  await expect(c.toggle("1", 1)).rejects.toThrow("not added");

  await gone.close();
  await expect(c.toggle("2", 1)).rejects.toThrow("no answer");
  await c.remove("2");
  expect(c.devices()).toEqual([]);
});

test("lets a device go that has nothing to switch", async () => {
  const s = site();
  const sensor = await simulatedSensor(s.net.device(1));
  cleanup.push(sensor.close);
  const c = await s.controller();
  expect(await c.commission(sensor.codes.manualPairingCode)).toEqual([]);
  expect([c.devices(), sensor.fabrics()]).toEqual([[], 0]);
});

test("refuses a wrong code without repeating it", async () => {
  const c = await site().controller();
  await expect(c.commission("1234-567-8901")).rejects.toThrow(/^this is not a Matter pairing code$/);
  await expect(c.commission("MT:NONSENSE")).rejects.toThrow(/^this is not a Matter pairing code$/);
});
