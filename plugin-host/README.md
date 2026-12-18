# plugin-host/
One JS runtime for all first-party plugins (`../plugins`). The app starts it and talks to it over a local WebSocket (JSON, modelled
on the Stream Deck SDK); protocol, processes and security are in [docs/PLUGINS.md](../docs/PLUGINS.md). Third-party plugins may be
any executable. Owner: Gemini.

| Command | What |
|---|---|
| `npm ci && npm run build` | Builds host and plugins into `dist/`. The macOS app looks for `dist/plugin-host/src/index.js`. |
| `npm run typecheck` | Types of host, plugins and tests |
| `npm test` | Builds, then tests; also starts the built host as its own process |

Needs Node 22.12 or newer; no runtime dependencies.
