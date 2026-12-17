// Fails when src/gen differs from what `npm run gen` would produce from ../../proto (used in CI).
import { execFileSync } from "node:child_process";
import { mkdtempSync, readdirSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const tmp = mkdtempSync(join(tmpdir(), "virtual-deck-gen-"));
try {
  execFileSync("buf", ["generate", "--template", "buf.gen.yaml", "--output", tmp], { stdio: "inherit" });
  const fresh = join(tmp, "src/gen");
  const names = new Set([...readdirSync(fresh), ...readdirSync("src/gen")]);
  const stale = [...names].filter((name) => {
    try {
      return !readFileSync(join(fresh, name)).equals(readFileSync(join("src/gen", name)));
    } catch {
      return true; // present on one side only
    }
  });
  if (stale.length > 0) {
    console.error(`Generated code is out of date: ${stale.join(", ")}. Run \`npm run gen\` and commit src/gen.`);
    process.exit(1);
  }
  console.log("src/gen is up to date");
} finally {
  rmSync(tmp, { recursive: true, force: true });
}
