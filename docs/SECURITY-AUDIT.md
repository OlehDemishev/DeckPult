# Security audit

**Date:** 2026-12-22 · **Branch:** `chore/security-audit` · **Checklist:** `~/Projects/SECURITY-CHECKLIST.md`, all 40 items

**Scope:** the Mac app with its editor and plugins, the links between app and deck, and the deck's side of them in `firmware/`, before
the first Mac release. **Not covered:** the Windows app (its own pass before its first release) and the web deck
(D-091, built later; items 7 and 9 describe the server without it, docs/LINK.md with it).
DeckPult has no server, no accounts and no payments, so many items do not apply. Smart-home code belongs to another branch at the
moment (`feat/smart-lamps`); it was read, not changed.

Status key: **OK**: done and checked; **Partial**: works, with a gap under "Left"; **No**: missing; **n/a**: does not apply, with
the reason. "Read" means checked in the code only, not by a test or on a device.

**Result:** nothing found that a stranger on the network or a web page could have used to run something on the Mac. One real weakness
is fixed: the local server for plugins had no limits for connections that never register, and did not refuse web pages. Three smaller
ones in the mail plugin are fixed. Two low findings in the smart-home plugin are open.

## A. Application code

| # | Item | Status | Where in the code | Fixed in this audit | Left |
|---|------|--------|-------------------|---------------------|------|
| 1 | Secrets only on the server | OK | There are no shared keys: weather and update check need none, everything else is the user's own. `gitleaks dir` on the built editor and plugin host: nothing. | — | — |
| 2 | Passwords as hashes | n/a | No accounts. The user's mail password must stay readable to log in; see item 20. | — | — |
| 3 | Sessions | n/a | No sign-in. What stands in its place, the links: `WifiServer.swift` (key per deck, AES-256-GCM, new keys per connection), the plugin token and the Claude hook secret (random, new on every start). | — | — |
| 4 | Validation at the receiver | OK | Messages from a deck: at most 33 KB, decoded as protobuf (`Link.swift:26`). Bindings: `HostActions.swift`, with limits for every string and step. Layouts and icons: `LayoutDocument.swift`, `IconFile.swift:34`. IDs are checked before they become a file name (`DocumentStore.swift`). | — | — |
| 5 | Parameterised queries | OK | No database. The same mistake in other clothes was looked for: Swift and plugins start programs with argument lists, never through a shell, except commands the user approved. AppleScript texts are built from fixed lists only. | IMAP: a line break in user, password or mailbox could add a command of its own. Refused now (`plugins/mail/index.ts:31`), with a test. | Windows parts of the plugins use `cmd /c start`: look at them in the Windows pass. |
| 6 | XSS | OK | Svelte escapes everything; no `{@html}`, `innerHTML` or `eval` in the editor. CSP `script-src 'self'`, `object-src 'none'` (`EditorFiles.swift:39`). The bridge takes messages only from the main frame of its own origin (`EditorWindowController.swift:181`); other pages and new windows are refused. | — | `style-src 'unsafe-inline'` stays: Svelte sets inline styles. |
| 7 | CSRF: web pages that call local servers | OK | Wi-Fi server: refuses any `Origin` (`WebSocketCodec.swift:68`). Claude hooks: secret, `Origin` and `Host` checked (`hook-server.ts:106`). | The plugin server accepted a request with an `Origin` and relied on the token alone. Refused now (`PluginHub.swift:464`), with a test. | — |
| 8 | HTTPS and headers | OK | All fixed addresses are `https`. The editor is served from the app itself, not from a web server. | — | Home Assistant is usually `http://` at home: the token is then readable on the home network. The user chooses the address. |
| 9 | CORS | n/a | No server for web pages; those that listen refuse browsers (item 7). | — | — |
| 10 | Limits against brute force | OK | Wi-Fi: 8 unauthenticated connections, 5 s each. Keys have 256 bits. Bluetooth: 6-digit code shown on the deck, new for each attempt, only in the first 2 minutes after power-on or while no computer is paired (`ble_hid.c:106`, read). | The plugin server had no limits before registration: any local program could hold connections open or make it buffer 4 MB each. Now 8 connections, 5 s, 256 KB (`PluginHub.swift:18`), with tests. | A device on the home network can keep the 8 places busy and delay a deck. Existing links go on. |
| 11 | Roles and closed areas | OK | A deck sends IDs only. A command runs after the user approved exactly this command on this computer (`HostActions.swift:433`); applications outside the usual folders need the same (`AppLocator.swift`). | The mail plugin opened any application, also by path, past that rule. Now only installed ones by name (`mail/index.ts:164`), with a test. | — |
| 12 | Access to others' data | OK | A plugin connection sees the settings and events of its own plugins only (`PluginHub.swift`, `aPluginGetsItsOwnSettingsAndEventsOnly`). A Wi-Fi deck is who its key says. | — | First-party plugins share one process: between them the separation is by our code, not by the system (D-061). |
| 13 | File uploads | OK | Icons: format, size and content hash checked; the name comes from the content. Layout files: at most 4 MB, structure checked, and they bring no actions for the computer, only tiles (`presets/io.ts`). | — | An imported page with the same page and key names as one of the user's gets the user's own bindings under a foreign label. It can start nothing that was not approved. |
| 14 | Money | n/a | No payments. | — | — |
| 15 | Production mode | OK | Development switches (`DECKPULT_DATA_DIR`, `DECKPULT_EDITOR_URL`, opening windows) are compiled into debug builds only; so are the web view's developer tools (`EditorWindowController.swift:137`). | — | `DECKPULT_SERIAL_PATH` works in release builds too: whoever sets it already runs programs as the user. |
| 16 | Fields that leak | OK | Plugin fields starting with `_` never reach the editor (`PluginHub.swift`, `editorSettings`). | — | Other settings, passwords among them, go to the editor page, which shows them in password fields. |
| 17 | Webhooks and OAuth | OK | No OAuth. Claude hooks: secret in a file only the user can read, compared in constant time, no secret means refusal, 1 MB limit (`hook-server.ts:87`–`117`). | The plugin token is compared in constant time as well (`PluginHub.swift:220`). | — |
| 18 | SSRF and redirects | OK | Addresses are fixed or typed by the user. `file:`, `javascript:`, `data:` are refused (`HostActions.swift:74`). | — | Links of other apps (`obsidian://`, but also `smb://`) open on a key press. Bindings come from the user only today; before presets can carry them, ask at the first press. |
| 19 | AI | OK | No model is called. "Quick prompt" opens a web page with the user's text. Claude's requests are answered by a person: a second tap cannot approve the next request (`claude-hooks.test.ts`). | — | — |
| 20 | Sensitive fields encrypted | Partial | Plugin settings and link keys are in the Keychain, on this Mac only (`PluginSettingsStore.swift:68`, `LinkKeyStore.swift`). | — | The deck keeps the Wi-Fi password and its link key unencrypted in flash (`wifi_link.cpp`, read): whoever holds the board can read them. Flash encryption burns fuses and cannot be undone; decide before selling or giving away boards. Until then, before passing a deck on: "Turn off Wi-Fi on the deck" deletes both, but traces can stay in the flash; erasing the whole flash leaves none. |
| 21 | Logs | OK | Looked through all log calls of the app, the plugins and the Wi-Fi and Bluetooth code of the deck: no passwords, keys, codes or commands. IMAP errors leave out the server's text. | — | The deck's log names the Wi-Fi network. |

## B. Dependencies and secrets

| # | Item | Status | Result | Fixed in this audit | Left |
|---|------|--------|--------|---------------------|------|
| 22 | Known vulnerabilities | OK | `npm audit` with and without development packages: 0 in `editor`, `plugin-host`, `tools/virtual-deck`. `trivy fs`: 0 for the Swift package too. | — | Nothing repeats this by itself: Dependabot alerts are off. Firmware libraries are not covered by either tool. The Node in the app needs an update with each Node security release (`app-macos/README.md`). |
| 23 | Container images | n/a | None. | — | — |
| 24 | Secrets in git history | OK | `gitleaks git --log-opts=--all`: 15 findings in 143 commits, all made up for tests: counting bytes, words like "test", the sample key of RFC 6455, and values derived from them. | Recorded in `.gitleaksignore`: the scan is clean, so a new finding stands out. | GitHub's own secret scanning and push protection are on. |
| 25 | `.gitignore` | OK | `.env`, `*.pem`, `*.key`, `signing/`; none was ever tracked. | Added `.env.*`, `*.p8`, `*.p12`, `*.cer`: what Apple signing brings along. | — |

## C. Mobile applications (read for the Mac app)

| # | Item | Status | Result | Left |
|---|------|--------|--------|------|
| 26 | Tokens in the Keychain | OK | See item 20. | — |
| 27 | HTTPS only | OK | App Transport Security is not weakened: no exception in either `Info.plist`. The app registers no links of its own. | — |
| 28 | Permissions | OK | Bluetooth, local network, Automation, each explained in English, German and Ukrainian. Accessibility only for window and side-strip functions. The app has one entitlement (Apple Events), its Node one (`allow-jit`), both with the hardened runtime. | Not sandboxed: starting the user's programs and commands is what it is for. |
| 29 | Nothing secret in the binary | OK | See item 1. The release script also refuses an app that names the builder's home folder. | — |

## D. Infrastructure and operation

| # | Item | Status | Result | Left |
|---|------|--------|--------|------|
| 30 | Database closed | n/a | None. The plugin server and the hook server listen on 127.0.0.1 only; the Wi-Fi server is open to the home network on purpose, and only while a deck has a key. | — |
| 31 | TLS | n/a | No server. Wi-Fi link: D-026. | — |
| 32 | Production secrets | OK | None exist yet. Certificate and notarization password stay in the keychain of the Mac that builds; the script takes only their names. | Oleh creates them. |
| 33 | Backups | n/a | No data of others. The code is on GitHub; layouts are on the user's computer and deck. | — |
| 34 | Monitoring | n/a | No service, and the app reports nothing. | — |
| 35 | Mail (SPF, DKIM, DMARC) | n/a | Sends no mail. | — |
| 36 | Updates | Partial | "Check for Updates" asks GitHub over HTTPS and opens the release page; it installs nothing itself. CI has read-only rights. | Until the app is signed and notarized a user cannot tell a real download from a changed one, except by the `.sha256` next to it. Actions in CI are pinned to versions, not commits. **Firmware updates do not exist yet: signature check (D-035) must come with the first one.** |

## E. Process and law

| # | Item | Status | Result | Left |
|---|------|--------|--------|------|
| 37 | Incident plan | Partial | Worst cases: a leaked Developer ID certificate (revoke it at developer.apple.com, release again with a new one) and a bad release (delete it on GitHub, publish a higher version). No data of users to report about. | No private way to report a hole: turn on "Private vulnerability reporting" in the repository. |
| 38 | GDPR | OK | We receive nothing. What leaves the computer, and where to, is now in `README.md`, "Privacy". | A new sentence there with every new service. |
| 39 | Self-attack | OK | Next section. | — |
| 40 | External penetration test | n/a | No data of customers. | Think about it again before selling boards. |

## Self-attack results

All run as tests, so CI repeats them.

| Attack | Result | Test |
|--------|--------|------|
| Web page connects to the plugin server, even with the right token | Refused (**it got in before**) | `PluginHubTests` |
| Program connects to the plugin server and stays silent, many times | Closed after 5 s, at most 8 wait; registered plugins go on (**no limit before**) | `PluginHubTests` |
| Large message before registering | Closed at 256 KB (**4 MB before**) | `PluginHubTests` |
| Plugin claims another plugin's id, settings or requests | Refused | `PluginHubTests` |
| Web page, wrong path, wrong key, unknown deck or silence at the Wi-Fi server | Refused or dropped; an unknown deck learns nothing | `WifiEndToEndTests` |
| Replayed, changed, shortened or oversized Wi-Fi packets | Connection dropped | `WifiEndToEndTests`, `CodecTests` |
| Web page, other host name (DNS rebinding), missing secret or huge body at the Claude hook server | Refused | `claude-hooks.test.ts` |
| Command that was never approved; application in a download folder; `/Applications/../tmp/X.app` | Does not start | `ActionEngineTests` |
| Editor page asks for a file outside its folder, opens a window, sends messages from an iframe | Refused | `DeckPultEditorHostTests` |
| Line break in mail user, password or mailbox | Refused before it is sent (**it was sent before**) | `mail-imap.test.ts` |
| Mail server with a certificate nobody vouches for | Refused | `mail-imap.test.ts` |
| Mail server that never stops sending | Cut off at 1 MB (**no limit before**) | `mail-imap.test.ts` |
| Mail tile that names an application by path | Refused (**it opened before**) | `mail-imap.test.ts` |

Not attacked: a real deck over the air, and the released app once it is signed.

## Added on 2026-12-30, before the first release

- **Web deck (D-091)**, not covered above. Read with its tests: only the files of the build are served, from memory, so no
  path reaches the disk; a `Host` that is not an IP address or a `.local` name is refused (DNS rebinding); a WebSocket with
  another `Origin` is refused (`CodecTests.swift`); strict `Content-Security-Policy`; the key stays in the part of the
  address a browser does not send. Accepted limits, in docs/LINK.md: the page comes over plain HTTP, and whoever sees the
  QR code can press that deck's keys.
- **Remembered Bluetooth decks** (issue 91): the app asks only for decks that answered before; a new one still needs the
  system's pairing with the 6-digit code. A deck that refuses the subscription is forgotten.
- **Item 36** is out of date: firmware updates exist and are signed (docs/FIRMWARE-UPDATE.md). The release key is still to
  be made (docs/LEFT-MAC.md).
- The two smart-home findings below are **fixed**: entity IDs are checked (`plugins/smart-home/index.ts`, `ENTITY_ID`), and
  lamps without a key are kept only up to 64 (`tuya.ts`).

## Open: smart-home plugin (closed, see above)

Read on `feat/smart-lamps`, not run. Reported to the session that works on it.

- **Low.** `ha_toggle` puts the part of the entity ID before the dot into the address of the Home Assistant call unchecked, so a made-up
  ID reaches other services. The ID comes from the user only today.
- **Low.** Each announcement of an unknown lamp on the network is kept and saved, without an upper limit. Any device on the home
  network can send them.
