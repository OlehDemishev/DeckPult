# plugin-host/
One JS runtime for all first-party plugins (`../plugins`). The app starts it and talks to it over a local WebSocket (JSON, modelled
on the Stream Deck SDK); protocol, processes and security are in [docs/PLUGINS.md](../docs/PLUGINS.md). Third-party plugins may be
any executable. Owner: Gemini.

| Command | What |
|---|---|
| `npm ci && npm run build` | Builds host and plugins into `dist/`, matter.js bundled into one file. The macOS app looks for `dist/plugin-host/src/index.js`. |
| `npm run typecheck` | Types of host, plugins and tests |
| `npm test` | Builds, then tests; also starts the built host as its own process |

Needs Node 22.13 or newer. No runtime dependencies: the built host runs without `node_modules`. matter.js is a development dependency
that the build bundles (docs/PLUGINS.md, Matter).
