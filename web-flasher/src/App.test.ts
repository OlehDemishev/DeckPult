// @vitest-environment happy-dom
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, it, vi } from "vitest";
import en from "../../i18n/en.json";
import App from "./App.svelte";

let app: Record<string, unknown> | undefined;

async function open(serial?: object) {
  if (serial) Object.defineProperty(navigator, "serial", { value: serial, configurable: true });
  app = mount(App, { target: document.body });
  await vi.waitFor(() => flushSync());
  await new Promise((done) => setTimeout(done));
  flushSync();
}

afterEach(async () => {
  if (app) await unmount(app);
  document.body.innerHTML = "";
  delete (navigator as unknown as Record<string, unknown>).serial;
  vi.unstubAllGlobals();
});

const list = [{ id: "a", name: "Board A", chip: "esp32s3", flash_mb: 16, file: "a.bin", sha256: "00" }];

it("sends other browsers to Chrome, Edge or the app", async () => {
  await open();
  expect(document.body.textContent).toContain(en["web.unsupported"]);
  expect(document.querySelector("button")).toBeNull();
});

it("asks for a board only after the user has chosen one, and says first that it is erased", async () => {
  vi.stubGlobal("fetch", async () => new Response(JSON.stringify(list)));
  const requestPort = vi.fn(async () => Promise.reject(new DOMException("No port selected", "NotFoundError")));
  await open({ requestPort });
  const button = document.querySelector<HTMLButtonElement>("button.primary")!;
  expect(document.body.textContent).toContain(en["board.warning"]);
  expect(button.disabled).toBe(true);
  document.querySelector<HTMLInputElement>("input[type=radio]")!.click();
  flushSync();
  expect(button.disabled).toBe(false);
  button.click();
  await new Promise((done) => setTimeout(done));
  flushSync();
  expect(requestPort).toHaveBeenCalledOnce();
  expect(document.querySelector("[role=alert]")).toBeNull(); // closing the browser's list is not an error
});

it("says so when the list of boards is missing", async () => {
  vi.stubGlobal("fetch", async () => new Response("", { status: 404 }));
  await open({});
  expect(document.body.textContent).toContain(en["web.no_boards"]);
});
