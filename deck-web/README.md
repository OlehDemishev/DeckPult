# deck-web/
Turns an iPad, tablet or phone into a DeckPult, in the browser (D-090, D-091). The Mac app serves this page; it speaks the
device side of the protocol (`tools/virtual-deck`) and draws the editor's tiles. The computer runs all actions, keys included.

## Use
DeckPult on the Mac: Settings, Decks, "Use an iPad or phone as a deck". Scan the code. On an iPad or iPhone, "Add to Home
Screen" gives the page the whole screen. Set Auto-Lock to Never: a page over HTTP cannot keep the screen on.

## Build
`npm ci` in `../tools/virtual-deck` and `../editor`, then here `npm ci && npm run check && npm test && npm run build`.
The Mac app bundles `dist` when it is built. `app-macos/README.md` lists the developer switches for a fixed code.

## Code
| File | What |
|---|---|
| `credentials.ts` | the code in the address, kept in the browser's storage |
| `session.svelte.ts` | the link: connect, retry, state for the page |
| `motion.ts` | springs, momentum, rubber band |
| `screen.ts`, `page.ts` | sizes; which tile is under a finger; dials; calendar |
| `App.svelte`, `PageView.svelte` | touches, page changes, folders; one page |

## Not there yet
Claude's questions, side strips, the weather panel, the full-screen calendar and statistics panels.

Dependencies: `@bufbuild/protobuf` (Apache-2.0, BSD-3-Clause), `@noble/ciphers` and `@noble/hashes` (MIT), Svelte (MIT);
the build writes their licences to `licenses.txt`.
