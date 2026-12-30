import { createHash } from "node:crypto";
import { describe, expect, it } from "vitest";
import { loadBoards, loadImage, type Board } from "./boards";
import { FakeBoard, type FakeOptions } from "./fake-board";
import { install, type State } from "./install";

// Does not compress, so that it takes more than one block.
const image = new Uint8Array(40_000);
for (let i = 0, x = 1; i < image.length; i++) image[i] = (x = (x * 48271) % 2147483647) & 0xff;
image[0] = 0xe9;

const board: Board = {
  id: "lcdwiki-es3c35p",
  name: "ES3C35P",
  chip: "esp32s3",
  flash_mb: 16,
  file: "lcdwiki-es3c35p.bin",
  sha256: createHash("sha256").update(image).digest("hex"),
};

async function run(options: FakeOptions = {}, load: () => Promise<Uint8Array> = async () => image) {
  const fake = new FakeBoard(options);
  const makers = fake.flash.slice();
  const states: State[] = [];
  await install(board, fake.port, load, (state) => states.push(state), () => {});
  expect(fake.opened).toBe(false); // the port is free again, whatever happened
  return { fake, makers, states, last: states.at(-1) };
}

describe("installing through Espressif's library", () => {
  it("erases the board, writes the image and compares it", async () => {
    const { fake, states, last } = await run();
    expect(last).toEqual({ step: "done" });
    expect(fake.events).toEqual(["erase", "write at 0"]);
    expect(fake.flash.slice(0, image.length)).toEqual(image);
    expect(fake.flash[image.length]).toBe(0xff);
    expect([...new Set(states.map(({ step }) => step))]).toEqual(["loading", "checking", "erasing", "writing", "done"]);
    const percents = states.flatMap((state) => (state.step === "writing" ? [state.percent] : []));
    expect(percents).toEqual([...percents].sort((a, b) => a - b));
    expect(percents.at(-1)).toBe(100);
  }, 20_000);

  it.each<[string, FakeOptions, string]>([
    ["another chip", { chip: 5 }, "wrong_chip"],
    ["too little memory", { flashMB: 8 }, "small_flash"],
    ["a port another program holds", { busy: true }, "port_busy"],
    ["a board that does not answer", { silent: true }, "no_answer"],
  ])("changes nothing on %s", async (_name, options, problem) => {
    const { fake, makers, last } = await run(options);
    expect(last).toEqual({ step: "failed", problem });
    expect(fake.events).toEqual([]);
    expect(fake.flash).toEqual(makers);
  }, 60_000);

  it("does not touch the board without a good image", async () => {
    const { fake, last } = await run({}, () => Promise.reject(new Error("wrong checksum")));
    expect(last).toEqual({ step: "failed", problem: "no_image" });
    expect(fake.events).toEqual([]);
  });

  it.each<[string, FakeOptions]>([
    ["the cable comes off", { unplugAfter: 1 }],
    ["the memory differs from the image", { badFlash: true }],
  ])("says that the board needs another try when %s", async (_name, options) => {
    const { last } = await run(options);
    expect(last).toEqual({ step: "failed", problem: "interrupted" });
  }, 60_000);
});

describe("the firmware files", () => {
  const serve = (body: BodyInit, status = 200) => (async () => new Response(body, { status })) as typeof fetch;

  it("takes only the image that the list describes", async () => {
    expect(await loadImage(board, serve(image))).toEqual(image);
    const damaged = image.slice();
    damaged[5]! ^= 1;
    await expect(loadImage(board, serve(damaged))).rejects.toThrow("checksum");
    await expect(loadImage(board, serve("", 404))).rejects.toThrow("404");
  });

  it("reads the list", async () => {
    expect(await loadBoards(serve(JSON.stringify([board])))).toEqual([board]);
    await expect(loadBoards(serve("", 404))).rejects.toThrow("404");
  });
});
