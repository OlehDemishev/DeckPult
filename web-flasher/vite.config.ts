import { readFileSync, readdirSync } from "node:fs";
import { svelte } from "@sveltejs/vite-plugin-svelte";
import type { Plugin } from "vite";
import { defineConfig } from "vitest/config";

/** The licences of the libraries in the page travel with it. */
const licenses = (packages: string[]): Plugin => ({
  name: "licenses",
  apply: "build",
  generateBundle() {
    const texts = packages.flatMap((name) => {
      const folder = new URL(`./node_modules/${name}/`, import.meta.url);
      const files = readdirSync(folder).filter((file) => /^licen[cs]e/i.test(file));
      if (files.length === 0) throw new Error(`no licence file in ${name}`);
      return files.map((file) => `==== ${name}: ${file} ====\n\n${readFileSync(new URL(file, folder), "utf8")}`);
    });
    this.emitFile({ type: "asset", fileName: "licenses.txt", source: texts.join("\n\n") });
  },
});

export default defineConfig({
  plugins: [svelte(), licenses(["esptool-js", "esp-flasher-stub", "pako", "atob-lite", "svelte"])],
  base: "./", // works in any folder of a web server
  server: { fs: { allow: [".."] } }, // ../i18n
  test: { include: ["src/**/*.test.ts"] },
  resolve: process.env.VITEST ? { conditions: ["browser"] } : undefined,
});
