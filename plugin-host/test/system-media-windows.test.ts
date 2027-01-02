import { spawn } from "node:child_process";
import { describe, expect, it } from "vitest";
import { MEDIA_KEYS, powershell, windowsDriver } from "../../plugins/system-media/windows.js";

/** In place of PowerShell: a Node program that answers each line, says nothing to "quiet" and ends on "end". */
const helper = () =>
  spawn(process.execPath, [
    "-e",
    `require("node:readline").createInterface({ input: process.stdin }).on("line", (l) => {
      if (l === "end") process.exit(1);
      if (l === "quiet") return;
      console.log("noise");
      console.log(JSON.stringify(l === "bad" ? { ok: false, error: "no device" } : { ok: true, value: l }));
    });`,
  ]);

describe("system-media on Windows", () => {
  it("answers requests in order and starts the helper again after it ends or hangs", async () => {
    const ask = powershell(helper, 500);
    await expect(Promise.all([ask("a"), ask("b")])).resolves.toEqual(["a", "b"]);
    await expect(ask("bad")).rejects.toThrow("no device");
    await expect(ask("end")).rejects.toThrow("ended");
    await expect(ask("c")).resolves.toBe("c");
    await expect(ask("quiet")).rejects.toThrow("does not answer");
    await expect(ask("d")).resolves.toBe("d");
    ask.stop();
  });

  it("sends only fixed words and numbers", async () => {
    const sent: string[] = [];
    const driver = windowsDriver(async (request) => {
      sent.push(request);
      if (request === "mic") throw new Error("no microphone");
      if (request === "playing") return null;
      if (request === "top") return { name: "A program with a very long name", percent: 12 };
      return { percent: 40, muted: false };
    });
    await driver.setVolume(140.4, true);
    await driver.mediaControl("next");
    await expect(driver.getMicMuted()).resolves.toBeNull();
    await expect(driver.nowPlaying()).resolves.toBe("");
    await expect(driver.topApp()).resolves.toEqual({ name: "A program with a ver", percent: 12 });
    await expect(driver.gpuPercent()).resolves.toBeNull();
    expect(sent.slice(0, 2)).toEqual(["setvolume 100 1", `key ${MEDIA_KEYS.next}`]);
  });
});
