// Puts matter.js and our controller into one file, so that the built plugin host needs no `node_modules` (docs/PLUGINS.md).
// Runs after `tsc`, whose output for `matter-controller.ts` it replaces.
import { build } from "esbuild";
import { readdir, readFile, rm, writeFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const outdir = `${root}dist/plugin-host/src/`;

/** DeckPult keeps the keys in its own settings; matter.js's SQLite storage would need modules Node does not have. */
const withoutSqlite = {
  name: "without-sqlite",
  setup(b) {
    b.onResolve({ filter: /\/sqlite\// }, ({ importer }) =>
      /[\\/]@matter[\\/]nodejs[\\/]/.test(importer) ? { path: "sqlite", namespace: "empty" } : undefined);
    b.onLoad({ filter: /.*/, namespace: "empty" }, () => ({ contents: "export {}" }));
  },
};

const result = await build({
  absWorkingDir: root,
  entryPoints: ["src/matter-controller.ts"],
  outfile: `${outdir}matter-controller.js`,
  bundle: true,
  platform: "node",
  target: "node22",
  format: "esm",
  minify: true,
  keepNames: true,
  legalComments: "none", // The licences are written below, in full and once each.
  metafile: true,
  logLevel: "warning",
  plugins: [withoutSqlite],
  // Some of the library still calls `require` for Node's own modules.
  banner: { js: 'import { createRequire as deckpultRequire } from "node:module"; const require = deckpultRequire(import.meta.url);' },
});

// Apache-2.0 and MIT ask for their text to come along with the code.
const packages = [...new Set(Object.keys(result.metafile.inputs).flatMap((p) => p.match(/node_modules\/((?:@[^/]+\/)?[^/]+)\//)?.[1] ?? []))].sort();
const notices = [];
for (const name of packages) {
  const folder = `${root}node_modules/${name}/`;
  const { version, license } = JSON.parse(await readFile(`${folder}package.json`, "utf8"));
  const file = (await readdir(folder)).find((f) => /^licen[cs]e/i.test(f));
  if (!file) throw new Error(`${name} has no licence file`);
  if (!["Apache-2.0", "MIT"].includes(license)) throw new Error(`${name}: licence ${license} was not checked against GPL-3.0`);
  notices.push(`${name} ${version} (${license})\n\n${(await readFile(folder + file, "utf8")).trim()}\n`);
}
await writeFile(`${outdir}matter-controller.LICENSES.txt`, notices.join(`\n${"-".repeat(80)}\n\n`));
// What `tsc` made of the configuration file is part of the bundle now.
await rm(`${outdir}matter-env.js`, { force: true });
