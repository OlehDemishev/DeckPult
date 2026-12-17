# editor/
Shared configuration editor: Svelte + TypeScript. Runs inside WKWebView (macOS) and WebView2 (Windows); talks to the
native shell through a small JS bridge. Shows a true-shape preview of each device. All strings from ../i18n. Owner: Gemini.

Phase 0 state: a scaffold — one placeholder page with the app name and the outline of every board in `../boards`, drawn
at true relative size and shape. The real editor arrives in Phase 3.

## Commands (Node 22, npm)

```sh
cd editor
npm ci            # install the exact versions from package-lock.json
npm run dev       # dev server with hot reload (http://localhost:5173)
npm run check     # svelte-check (strict TypeScript), fails on warnings
npm test          # vitest (i18n helper)
npm run build     # static files in dist/ with relative asset paths
npm run preview   # serve dist/ to look at the build
```

CI (Ubuntu, Node 22): `npm ci && npm run check && npm test && npm run build`.

## Notes

- Strings: `src/lib/i18n.ts` imports `../i18n/{en,de,uk}.json`. Keys are typed from `en.json`
  (`t("editor.placeholder")`); a missing or empty translation falls back to English; `{name}` placeholders are replaced
  from `t(key, { name })`. No UI text in components. Language: first supported entry of `navigator.languages`.
- Boards: `src/lib/boards.ts` bundles `../boards/*.json` at build time.
- The build uses relative paths (`base: "./"`), but Vite emits a `<script type="module">`, which Chromium (WebView2)
  refuses to load from `file://`. The shells should serve `dist/` from a virtual origin: WebView2
  `SetVirtualHostNameToFolderMapping`, WKWebView a `WKURLSchemeHandler` (or `loadFileURL` — not verified yet).
- Light and dark mode follow the system (`prefers-color-scheme`).

## Dependencies (all dev; the build output has only Svelte's runtime, MIT)

| Package | Version | Licence |
|---|---|---|
| svelte | 5.61.1 | MIT |
| @sveltejs/vite-plugin-svelte | 7.3.3 | MIT |
| vite | 8.4.4 | MIT (pulls in lightningcss, MPL-2.0) |
| svelte-check | 4.8.1 | MIT |
| @tsconfig/svelte | 5.0.9 | MIT |
| typescript | 6.0.3 | Apache-2.0 |
| vitest | 5.1.2 | MIT |
