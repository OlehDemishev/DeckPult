# DeckPult — Plugin Protocol & Host (Phase 5)

How plugins (`plugin-host/` + `plugins/`, and third-party executables) talk to the DeckPult host app (`app-macos`, `app-windows`). Implements **D-060** through **D-067**.

State: the macOS app and the Windows app run the plugins. The Windows side is tested by CI on a Windows server only, not yet on a
computer with a deck. On Windows `system-media` asks one PowerShell that stays open (`plugins/system-media/windows.ts`); tried on a real laptop,
reading only.

## Processes

- The host app starts a local WebSocket server bound strictly to **`127.0.0.1`** on an ephemeral port, then
  `node plugin-host/dist/plugin-host/src/index.js` with `DECKPULT_PLUGIN_PORT`, `DECKPULT_PLUGIN_TOKEN` (random, 256 bit, new
  for each run of the app) and `DECKPULT_PLUGIN_LIFELINE=stdin`.
- The released Mac app brings its own Node.js and uses no other (D-049). `swift run` and the Windows app use the installed one.
- What the plugin host prints goes to the system log (subsystem `org.deckpult.app`, category `plugins`). Plugins must not print
  account names, passwords or what a server answered.
- If the host ends by itself, the app says so in the log and starts it again after 1, 5 and 30 seconds, then leaves it off. The
  count starts over once a host ran for a minute. `plugins.list` gives the editor the reason: `node_missing`, `host_missing` or
  `crashed`.
- The host ends with the app. With `DECKPULT_PLUGIN_LIFELINE=stdin` it ends when its stdin closes, which the system does even
  after a crash of the app. Without it, it gives up after 10 failed connections in a row.
- One copy of the app per data folder (`app.lock`); a second one ends at once.
- `plugins/package.json` must say `"type": "module"`. Without it TypeScript builds the plugins as CommonJS and the host cannot
  start; `plugin-host/test/built-host.test.ts` starts the built host to catch this.

## Security

- The first message of a connection must be `register` with the right `token`; otherwise the connection is closed.
  Until then it may stay 5 s, send 256 KB and be one of 8 such connections. A request with an `Origin` header, which means a web
  page, is refused.
- A connection gets the settings and events of the plugins it registered and no others, and can save only their settings. A plugin
  id belongs to the connection that registered it first. All first-party plugins share one connection and one process (D-061):
  between them the separation is made by the plugin host, not by the system.
- Settings (tokens, IMAP passwords, Tuya local keys) are in the macOS Keychain, one item per plugin
  (`org.deckpult.plugin-settings`), and are **never** sent to a deck (D-030, D-034). Files of older builds
  (`<dataDir>/plugins/<pluginId>.json`) are moved there and deleted. On Windows they are in
  `%LOCALAPPDATA%\DeckPult\plugin-settings.json`, encrypted for the Windows user with DPAPI. Action `params` are *not* secret: they are in
  `<dataDir>/actions/`. A secret belongs in the settings, and a tile refers to it by id.
- A settings field whose name starts with `_` is private to the plugin: `plugins.getSettings` leaves it out and
  `plugins.saveSettings` ignores it, so it never reaches the editor page. Both apps do this.

## Messages (JSON text frames)

### Plugin → Host

| `event` | Payload | Purpose |
|---|---|---|
| `register` | `{ token, plugins: PluginManifest[] }` | Authenticates and announces plugins with their action and settings schemas |
| `setTile` | `{ deviceId, pageId, keyId, label?, iconId?, bgColor?, valueText?, progress?, toggleState? }` | Sends `TileUpdate` to the connected deck. A field left out stays as it was; `bgColor` 0 is the deck's own colour. The app cuts `valueText` to 31 and `label` to 47 bytes of UTF-8; a Cyrillic letter takes two |
| `switchPage` | `{ deviceId, pageId }` | Sends `ActivePage` to the connected deck |
| `holdPage` | `{ deviceId, pageId \| null }` | Opens a page and keeps it while the plugin waits for the user: app rules do not switch away. With `null`, or when the connection ends, the deck returns to the page the app knows last (an app rule, a "go to page" action or a pressed host key; decks do not report swipes) |
| `questions` | `{ pluginId, questions: [{ id, sessionId, project, text, answers: [{ text, label, action }] }] }` | Claude Code plugin only, and only if `registered` lists the feature `questions`: every question that waits in Claude now, oldest first (docs/CLAUDE-QUESTIONS.md) |
| `openQuestion` | `{ pluginId, deviceId }` | Likewise: opens the waiting question on that deck |
| `saveSettings` | `{ pluginId, settings }` | Stores the given fields; the others stay as they are (the same holds for the editor) |
| `request` | `{ pluginId, request: { id, title, source, detail, position, count, expiresInMs } \| null }` | What the plugin waits on the user for, shown as a card in the macOS menu bar panel with Deny and Approve; `null` once nothing waits. One per plugin, the newest replaces the one before. Texts are final, in the app's language; the app cuts `title` and `source` to 120 and `detail` to 500 characters. Gone when the plugin's connection ends |

### Host → Plugin

| `event` | Payload | Purpose |
|---|---|---|
| `registered` | `{ language, features: string[], devices: DeviceSummary[], settings: Record<pluginId, object> }` | Confirms registration; the app's language (`en`, `de` or `uk`), what it can do beyond the first version (`questions`), current devices and this connection's settings |
| `keyDown` | `{ deviceId, pageId, keyId, pluginId, actionId, params }` | A tile bound to a plugin action was pressed |
| `encoder` | `{ deviceId, pageId, keyId, pluginId, actionId, delta, layer, pressed, params }` | A virtual encoder bound to a plugin action was turned or tapped |
| `willAppear` | as `keyDown` | A tile is bound to the action on a connected deck. Sent after `registered`, a saved change and a new layout, possibly again for the same tile |
| `willDisappear` | as `keyDown` | The tile is bound to something else now, or its deck disconnected |
| `settingsChanged` | `{ pluginId, settings }` | The settings were saved, by the editor or the plugin itself; all fields |
| `answerRequest` | `{ pluginId, requestId, verdict: "allow" \| "deny" }` | The user answered the shown request in the app. The plugin ignores an answer to a request that has gone meanwhile |

Two marks for settings fields in a manifest: `readOnly` (the plugin fills it in; the open Plugins dialog reads it again every 1.5 s) and
`once` (an order to the plugin, such as a pairing code: the editor sends it once and empties the field).

`keyUp` and `keyLong` are reserved: the SDK knows them, the macOS app does not send them yet.

## Texts and languages

First-party plugins hold no text for the user, only keys of `i18n/{en,de,uk}.json` (golden rule 7, D-070).

- **Manifests.** `name`, `description`, `label` (also of options) and `placeholder` are keys, product names and examples such as
  `light.desk_lamp` included: one rule without exceptions, so that a test can check it. The editor looks them up in its own language
  (`Editor.pluginText`).
- **Third-party plugins** write plain text there. A text that is no key is shown as it is.
- **Tiles.** The app names its language in `registered`. A plugin gets a text with `ctx.t("plugin.mail.tile.unread", { n: 3 })`; the
  compiler refuses unknown keys. The build copies the catalogs into `plugin-host/dist/i18n`. Without a language, or with an unknown one,
  it is English.
- **Answers for Claude Code** (`message` of a denial) are translated too, since Claude Code can show them.
- **Not translated:** log messages, and what comes from elsewhere (tool and track names, mail subjects, the status files of Gemini and
  AI Hub Bar).

Keys: `plugin.<plugin id>.name` and `.desc`; `….action.<id>.name` and `.desc`; `….action.<id>.param.<key>.label`, `.placeholder` and
`.option.<value>`; `….setting.<key>.label` and `.placeholder`; `….tile.<text>` for a tile; `….reason.<text>` for Claude Code;
`plugin.smart-home.matter.<text>` for the Matter status in the settings.
Keep `.tile.` texts short: a tile takes 31 bytes, about 15 Ukrainian letters.

To add a text: put the key into all three catalogs, then use it. `plugin-host/test/texts.test.ts` fails when a manifest text has no key
in one of the languages, when nothing uses a `plugin.` key, and when a tile text is too long. `scripts/check-i18n.py` compares the
catalogs with each other.

## First-Party Plugins (`plugins/`)

1. **`claude-code`** — session status, Confirm / Cancel / Stop when Claude Code asks for permission (`D-069`), optional AI Hub Bar limits (`D-062`); see below.
2. **`gemini`** — Gemini CLI status from a JSON file, and the generic quick AI prompt action (`D-063`). Nothing writes that file yet:
   Gemini CLI does not, so the tile shows Ready until a hook or script does.
3. **`system-media`** — CPU, RAM, disk, graphics, swap, network speed, uptime, busiest app, volume, clock with the date, calendar (the deck draws the month, D-057), microphone off/on (macOS), now playing, and playback controls. CPU is the busy share of time between two readings;
   RAM on macOS counts app memory, wired and compressed from `vm_stat`, as Activity Monitor does. Spotify and Music each get a script of
   their own, asked only while running: a script that names an application that is not installed does not compile. Browsers are not asked.
4. **`window-management`** — halves, thirds, maximize, next display, minimize all, cycle app windows (`D-065`). On macOS a window is placed
   in the usable part of its own screen (`NSScreen.visibleFrame`, so beside the Dock and below the menu bar).
5. **`mail`** — read-only multi-account IMAP over TLS (`node:tls`): unread count, last sender/subject, open mail client (`D-064`).
6. **`smart-home`** — Home Assistant REST API, Matter, and Tuya lamps (LSC and others) on the local network (`D-066`, `D-067`); see below.

### Smart home: one kind of lamp

What a lamp is connected through matters only when it is added. Each way is a `LightSource` (`home.ts`): `tuya.ts`, `matter.ts`,
`home-assistant.ts`. A source lists its lamps, what each can do and its state, and carries out a change (on, brightness, white tone, hue).
Tiles, dials, names and the editor's list are written once, in `home.ts`; another way to connect lamps is one more source.

- **Actions.** `lamp_toggle`, `lamp_brightness`, `lamp_white`, `lamp_colour`, `lamps_off` (lamps only, never sockets). On a dial, a drag turns
  the value and a tap switches; `lamp_toggle` on a dial dims. Tiles made with the earlier names (`tuya_toggle` and so on) keep working.
- **The lamp used last.** `deviceId: "last"` stands for the lamp last used on that deck, so one set of colour keys serves all lamps. Such a dial
  shows the lamp's name; the deck cannot outline a chosen lamp.
- **Two levels.** The page "Smart home" lists the devices, one `lamp_open` tile each: name, on or off. A tap opens the device's own page, holding
  the tile switches the device. The plugin acts when the key is let go (`keyUp`), unless `keyLong` came first; both apps pass these on to plugins.
  The device's page is not stored anywhere: it is the other page of that deck with most tiles for the device, so pages may be renamed and
  moved. Without one, a tap switches.
- **A device's page** has only what the device can do: brightness, on/off, timer, white tone, ready keys for white, warm white and eight colours (no words, only their colour), "Back". It ignores swipes to the sides, so
  a finger beside a bar does not leave it. `showName: true` makes a tile show the device's name, also after a rename.
- **Timer.** `lamp_timer` uses the lamp's own countdown (Tuya data point 26), so it runs without the computer. A tap starts or ends 30 minutes,
  the bar sets 0 to 100. The countdown flips the switch, so the lamp is switched on with it. Matter and Home Assistant lamps have none here;
  there are no schedules by time of day.
- **The pack.** `lamps_page` belongs on a folder tile: the deck opens the page by itself, the plugin shows how many lamps are on. The editor's
  "Add the page to the deck" adds the pack `home-smart` and puts this tile on the main page if a place is free there. It moves nothing.
  Pressed again, it adds only devices that have no tile yet. A device's page is one view: if the deck's own
  grid has no room, it gets 5 × 4 places (upright 4 × 5) with brightness as a large square. `compact: true` is for a bar on such a low tile, which
  shows a value but no label: the value then says what it is ("Warm white", "Timer", "0:30").
- **Dials with a level.** The deck draws `progress` of a dial as a bar that follows the finger before the plugin has answered. One step
  (`delta` 1) is therefore 5 % of the bar in every action that sends `progress`: 5 percent of brightness or white tone, 18° of hue.
- **Settings.** `lights` is the list for the editor, without keys; `homeOrder` renames or removes a device; names are in `_names`. A lamp of
  a Matter bridge is only hidden (`_matterHidden`); the bridge goes with its last lamp.
- **Home Assistant.** Address and long-lived token; its `light.*` entities are asked every 10 seconds.
- **Hue and Aqara** come through Matter from their bridge or hub. Their own local interfaces are not used.

### Tuya lamps (LSC, Smart Life and others)

Protocol versions 3.3, 3.4 and 3.5, written from the formats in [tinytuya](https://github.com/jasonacox/tinytuya) (MIT; none of its code is
used). `tuya-protocol.ts` has the messages, `tuya-connection.ts` one connection, `tuya-discovery.ts` the search, `lamp.ts` what a lamp can do,
`tuya.ts` the source and the wizard's orders, `tuya-cloud.ts` the one request for keys.

- **Finding.** Devices announce themselves on UDP 6666 and 6667; 3.5 devices also answer a call on 7000. The announcement gives id, address
  and version, so a new address is followed. Without a version each of the three is tried. DeckPult listens only once a lamp has a key or
  the user searches.
- **Keys.** Every device has a local key that only Tuya can tell. The editor (Smart home → Add a device → LSC, Tuya, Smart Life) explains the way through a free developer
  account and asks Tuya once for names and keys; or a key is typed in. Access ID and secret are not kept. This is the only request to
  Tuya: switching never uses the cloud. A lamp that is reset or added anew gets a new key.
- **Where they are.** Ids, addresses and keys are in the private setting `_tuya` (Keychain). The editor gives orders in `tuyaOrder`, which
  the plugin empties at once, and reads `lights` and `tuyaStatus`, which hold no keys. Log messages quote no request and no key.
- **Announcements are not signed**, so any device on the network can send them. Unknown devices are taken only during a search, at most 64,
  and are not stored; a new address of a lamp is stored once the lamp has answered there with its key; a connected lamp keeps its address.
- **What a lamp can do** is read from its data points: 20–24, or 1–5 in older ones.
- **State.** Connections stay open, so tiles follow the phone app. A tile that shows the lamp takes the colour of its light. A key for one
  setting ("Warm") keeps its look and is marked while the lamp is at that setting. A lost lamp shows "No answer" and is tried again after
  5 seconds, then less often, at most a minute apart.
- **Fields for the editor.** `managed`: a setting with a place of its own, not in the form. `optionsFrom`: a parameter's options come from a
  setting. `keyOnly`: a parameter that a dial does not have, because it turns it.
- **Pack.** `presets/home-smart.json` puts the user's lamps into its tiles (`$lamp1`…, and `$lamp` on the page made once per lamp); see `presets/README.md`.

### Matter

DeckPult is a Matter controller with a fabric of its own, built on [matter.js](https://github.com/matter-js/matter.js) 0.18.

- **Adding a device.** Paste its pairing code (11 or 21 digits, or the text of the QR code, `MT:…`) into the editor (Smart home → Add a device).
  The device must already be on the local network and in pairing mode. A new device therefore goes into Apple Home, Google Home or another
  Matter app first; that app then shares it (multi-admin) and shows a new code. There is no Bluetooth pairing and no handing out of
  Wi-Fi or Thread credentials. The settings show the result and a list `node ID / endpoint  name`; a tile takes the first two.
- **Removing** a device tells it to forget DeckPult. One that does not answer is forgotten here only and keeps its entry until it is reset.
- **Lamps** use the common actions above, with colour as hue and saturation or, where a lamp has no such command, as x and y.
- **Action** `matter_toggle` is for sockets and switches: on/off, and brightness with an encoder where the device can dim. Tiles follow changes made elsewhere.
- **Keys.** The fabric's private keys and what is known of the devices are in the private setting `_matter`, so in the Keychain, never in
  tile parameters, the editor, files or the log. matter.js gets no file system, reads no arguments or environment, and creates no
  `~/.matter`. A pairing code is emptied as soon as the plugin has it. Losing `_matter` means adding every device again.
- **Not checked:** whether the maker's certificate is on the CSA's list. That needs the internet (D-067's spirit: local only). The code
  itself and the device's own signatures are checked. matter.js is not certified by the CSA.
- **Build.** matter.js (Apache-2.0) and its `@noble/*` packages (MIT) are development dependencies. `plugin-host/scripts/bundle-matter.mjs`
  puts them and `matter-controller.ts` into one file of 2.6 MB, next to `matter-controller.LICENSES.txt`, which has to ship with it. It stops
  at a package with another licence. The built host needs no `node_modules` and loads the file only when a Matter device is or was added.
- A packaged Mac app needs `NSLocalNetworkUsageDescription` in its `Info.plist`: macOS asks before a program may reach devices on the network.

### Claude Code hooks

The plugin listens on `127.0.0.1:47832` (setting `hookPort`). The editor's Plugins dialog shows the hooks to put into
`~/.claude/settings.json`; they post each hook's input with `curl`.

On Windows, Claude Code runs a hook in Git Bash or, where that is not installed, in PowerShell. The editor's Windows snippet means
the same in both: it goes to `"$HOME/.deckpult"` (Git's curl cannot open a path with letters outside the system's code page), calls
`curl.exe` and ends with `; exit 0`. CI runs it in both shells on a real Windows
(`plugin-host/test/windows-hook.test.ts`).

- **Secret.** On every start the plugin writes a new random token to `~/.deckpult/claude-hook.header` (folder 0700, file 0600), or for a
  port other than 47832 to `claude-hook-<port>.header`, so that a second copy of DeckPult on another port (a developer build next to the
  installed app) leaves the first one's secret alone. The editor's hooks name the file for the port it shows. `curl`
  reads the header from that file, so it is neither in Claude's settings nor in a process list. Requests without it, with an
  `Origin` header or for another `Host` get 403; a body over 1 MiB gets 413.
- **When the deck asks** (D-069). Only when Claude Code would ask the user (`PermissionRequest`), not before every tool. The question
  is open in Claude and on the deck at once; the first answer counts, also next to other programs with such a hook. Claude's own
  questions and plans (`AskUserQuestion`, `ExitPlanMode`) stay in Claude: they need more than a yes.
- **The page opens by itself.** While a request waits, each deck shows the page with its Confirm tile (`holdPage`), then returns.
  A deck whose screen is off stays dark.
- **Answered in Claude.** Claude Code does not tell a waiting hook that. The request leaves the deck when that tool has run
  (`PostToolUse` with the same session, tool and input), with the next prompt, or when the turn ends. Until then a key press for it
  has no effect in Claude. After a "no" in Claude it can stay until one of these, 2 minutes at most.
- **Several sessions.** Tool requests wait side by side. The status tile shows the oldest (`Approve Bash · project (1/2)`), and a key
  answers that one only. Confirm is ignored in the first second after a request came up, so that a double tap does not approve
  the next one unseen. A request goes away when its hook does, or after 2 minutes; the question then stays in Claude.
- **On the Mac.** The macOS menu bar panel shows the same request as a card (project, tool, the command or file, its place in
  the queue, time left) with Deny and Approve, and the menu bar icon gets an orange dot while it waits. The card answers that
  request only: one that has gone meanwhile is not answered by a late click. It appears only when the deck would ask too, so
  a Confirm tile is still needed.
- **Stop** denies the waiting request and ends that session's turn (`"interrupt": true`). Without a waiting request it does nothing.
- **No decision** (Claude asks in its own way) while no connected deck has a Confirm tile, when DeckPult is not running, and when a
  request is refused.
- A port that cannot be used is logged and shown on the status tile (`Hook port error`). Changing the port takes effect at once.

### Codex and Antigravity hooks

The same server, paths `/hook/codex/<kind>` and `/hook/antigravity/<kind>`, the same secret. The dialog shows what to add to
`~/.codex/hooks.json` (trust it with `/hooks`) and `~/.gemini/config/hooks.json`. What each agent allows:
docs/CLAUDE-QUESTIONS.md, "Other agents". Neither snippet has been run in a shell on Windows.

## Opening applications

Not part of the plugins, but the same question: what may a layout from somebody else start? `openApp` opens applications in
`/Applications`, `~/Applications` and the system's own folders. One anywhere else, whether named by path or by bundle id, needs approval on
this computer first, like a shell command (D-034). Preset files carry no host actions today; the check is for the day they do.

## What is tested, and what is not

Automatic (`npm test` in `plugin-host`, `swift test --package-path app-macos`): the built plugin host started by the app's launcher
against the real hub over loopback, with a key press from a simulated deck that answers a Claude Code hook; hook access rules,
parallel sessions and the copied `curl` command; settings separation and migration; restarts, output and end of the host; limits of
widget commands; application approval; a key in all languages for every manifest text, and the app's language on the tiles. Matter runs
against simulated devices (matter.js device nodes with real pairing and encryption on a network in memory): pairing by digits and QR code,
on/off, dimming, changes at the device, restart, removal. Tuya lamps run against simulated ones on real sockets, in all three versions,
with messages made by tinytuya as reference; tinytuya's own client was run by hand against the simulated lamps on 2026-12-22. The other plugins' logic runs against mocks.

By hand on 2026-12-21: the macOS app with the built host and a virtual deck on a pseudo terminal, and real `claude -p` sessions with
the editor's hooks: Confirm let the command run, Cancel denied it, Stop ended the turn; the status tile showed Idle, the request,
Working… and Stopped. The CPU, RAM, volume, now-playing and Gemini status tiles, compared with `top`, `vm_stat` and the volume
settings. Then, on the owner's yes, the window, volume and playback keys through the plugin code: windows land exactly in the
visible frame, volume and mute follow the key and the encoder, and the playback keys send to Music what `osascript` would.

Not tested: a real Matter device (and with it the real network, Wi-Fi or Thread, and sharing from Apple or Google Home), real mail, Home Assistant, a real Tuya lamp or a real request for keys, moving windows, playback control, and anything on a
real deck.
