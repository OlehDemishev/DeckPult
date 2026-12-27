import { readFileSync, readdirSync } from "node:fs";
import { svelte } from "@sveltejs/vite-plugin-svelte";
import type { Plugin } from "vite";
import { defineConfig } from "vitest/config";

/** The licences of the libraries and fonts in the page travel with it. */
const licenses = (packages: string[]): Plugin => ({
  name: "licenses",
  apply: "build",
  generateBundle() {
    const texts = packages.flatMap((name) => {
      const folder = new URL(`./node_modules/${name}/`, import.meta.url);
      const files = readdirSync(folder).filter((file) => /^licen[cs]e/i.test(file));
      if (files.length === 0) return [`==== ${name}: ${JSON.parse(readFileSync(new URL("package.json", folder), "utf8")).license} ====`];
      return files.map((file) => `==== ${name}: ${file} ====\n\n${readFileSync(new URL(file, folder), "utf8")}`);
    });
    this.emitFile({ type: "asset", fileName: "licenses.txt", source: texts.join("\n\n") });
  },
});

const LIBRARIES = ["@bufbuild/protobuf", "@noble/ciphers", "@noble/hashes", "@fontsource/inter", "@phosphor-icons/web", "svelte"];

export default defineConfig({
  plugins: [svelte(), licenses(LIBRARIES)],
  base: "./",
  server: { fs: { allow: [".."] } }, // ../editor, ../i18n, ../boards, ../tools/virtual-deck
  // The Mac app hands out whole files, each over a connection of its own: few files, no source of its own for each font.
  build: { assetsInlineLimit: 0, chunkSizeWarningLimit: 1000 },
  test: { include: ["src/**/*.test.ts"] },
  resolve: { dedupe: LIBRARIES, ...(process.env.VITEST ? { conditions: ["browser"] } : {}) },
});
