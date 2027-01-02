# app-windows/
.NET 8 + WPF tray shell: transports (serial, WinRT BLE GATT, WebSocket), action runner + allowlist, foreground-app watcher,
macro recorder, esptool flasher, WebView2 hosting the shared editor. Unsigned in v1. Owner: Opus.
Tested on the owner's Windows laptop over OpenSSH; CI builds on windows-latest.

Phase 2 state: the app finds decks over USB, Bluetooth and Wi-Fi ([docs/LINK.md](../docs/LINK.md)), runs
Hello/HelloAck/Ping/Pong with them and lists them in the tray menu (link name, "firmware update needed"), with a Wi-Fi
set-up window per deck that has USB or Bluetooth. Bluetooth stays provisional until risk test R1 passed on a board.

Phase 3 state: one layout document per deck, kept in step with the deck, and the shared editor in a WebView2 window
([docs/EDITOR.md](../docs/EDITOR.md)). The tray menu has "Edit layouts…" and, per deck, "Edit layout…".

Phase 4 state: keys can open an application or a link, run a command, run several such steps and switch the deck's page;
pages can follow the application in front. The deck sends only ids; what they do is stored in `%LOCALAPPDATA%\DeckPult`
(`actions\<deviceId>.json`, `allowlist.json`), never in the roaming folder: an approval is for one computer.

| Part | What it does |
|---|---|
| `Actions/HostActions.cs` (Core) | The action model, the allowlist and `ActionEngine`: a command runs only if the SHA-256 of command and working folder was approved here; an application outside the usual folders opens only after approval. |
| `Actions/AppLocator.cs` (Core) | Finds an application by full path (`.exe`, `.lnk`), id or name. Usual folders: Program Files (both), Windows, `%LOCALAPPDATA%\Programs`, `...\Microsoft\WindowsApps`, the two Start menus. |
| `Actions/StartMenuApps.cs` (Core) | The list the editor offers: Start-menu shortcuts; the id is the program's name without `.exe`. Store apps without a shortcut are not listed yet. |
| `Actions/ProcessRunner.cs` (Core) | `cmd.exe /d /s /c "command"`, no window, ended with everything it started after 60 s. A widget's command: 10 s, the first 64 KB of output; its console is set to UTF-8 (`chcp 65001`), and what is not valid UTF-8 is read in the system's code page. |
| `Actions/ActionEngine.Widgets.cs`, `Actions/CpuMeter.cs` (Core) | Live widgets: looked at once a second, each read at its own interval, sent when the value changed and again after every `LayoutState`. Volume tiles and the volume dial (5 % per step, a tap mutes). |
| `Actions/ActionEngine.Side.cs`, `Actions/SideStrips.cs` (Core) | The strips beside the grid (D-051): volume, mute, lock, and whether music plays or paused in the last 5 minutes. Read once a second while a deck is connected, sent on change and after every `LayoutState`. |
| `WindowsMedia.cs` (Windows) | Whether a player Windows knows plays (`GlobalSystemMediaTransportControlsSessionManager`), never what. Locking is `LockWorkStation`. |
| `WindowsVolume.cs`, `WindowsLoad.cs` (Windows) | Volume and mute of the default output through Core Audio (COM), `GetSystemTimes` for the CPU (busy share between two readings), `GlobalMemoryStatusEx` for memory. |
| `WindowsActions.cs`, `ShortcutTarget.cs`, `ForegroundAppWatcher.cs` (Windows) | ShellExecute for applications and links, the shell's ShellLink object for shortcut targets, `SetWinEventHook(EVENT_SYSTEM_FOREGROUND)` for the application in front (windows of elevated programs are not seen). |
| `Plugins/PluginHub.cs`, `Actions/ActionEngine.Plugins.cs` (Core) | The loopback WebSocket server of [docs/PLUGINS.md](../docs/PLUGINS.md): token, one owner per plugin id, tiles, keys, dials, settings, `request` and `holdPage`. |
| `Plugins/PluginHostProcess.cs` (Core) | Starts `node.exe` (from the PATH or `Program Files\nodejs`) with the bundled host, restarts it after 1, 5 and 30 s, ends it by closing its stdin. |
| `Plugins/PluginSettings.cs` (Core) | `%LOCALAPPDATA%\DeckPult\plugin-settings.json`, encrypted with DPAPI. Fields starting with `_` never reach the editor. |

Per deck the tray menu also has Screen → Off / Wake (`Link/DeckScreen.cs`, D-029).

What a plugin waits for (a Claude Code tool call) is in the tray menu with Approve and Deny.

A folder to hand to somebody, with its own Node.js, the web deck and (if given) firmware and board images:
`scripts\package-windows.ps1 <version>` (see its head). Nothing is signed or published.

Plugins need Node.js 22.13 or later: the packaged app brings it, a development build takes the computer's. The build copies `plugin-host/dist` (from `npm ci && npm run build` in
`plugin-host/`) to `plugin-host\dist\` in the output when it exists; the editor's Plugins dialog says what is missing.

Screen settings of a deck (`DeckPult.Core/Display/`, file `%LOCALAPPDATA%\DeckPult\deck-settings.json`, the Mac app's
format): brightness, sleep, dark, light, as Windows or on a schedule, the colour key of the side strip, less light over night,
the time and the clock while asleep, the app's language.

Settings (tray menu, double click on the icon, or starting the app again; only one copy runs): General (open at login
through the user's Run key, language, version and update check, data folder) and Decks (the above, name, screen off and
wake, whether pages follow the application in front).

What else is missing: [docs/LEFT-WINDOWS.md](../docs/LEFT-WINDOWS.md). The web deck (`Wifi/WebDeck.cs`) needs the build of `deck-web/` in `webdeck\` next to the app; the app then presses that
deck's keys itself (`SendInput`), which Windows drops while a window run as administrator is in front. The weather panel (`Weather.cs`) has its own tab in Settings, as on the Mac. The app has not run on a real Windows computer; the
logic in Core is tested on macOS, and CI runs parts of `DeckPult.Windows` on a Windows server (`tests/DeckPult.Windows.Tests`).

## Layouts, icons, editor (DeckPult.Core, tested on macOS/Linux)

| File | What |
|---|---|
| `Layouts/LayoutStore.cs` | `decks/<device_id>.json` (document, name, last Hello, `syncedRevision`, `edited`, `sendRequested`) and `icons/<icon_id>.dpi`. Temporary file + rename for every write; an unreadable file becomes `*.bad` (`.2.bad`, … never overwritten) and is logged; ids are checked against their exact form before they become paths; leftovers of interrupted writes are removed. |
| `Layouts/LayoutDocument.cs` | The document (format 1, pages as canonical proto3 JSON through Google.Protobuf; unknown fields or format refused) and `LayoutRules`, the limits of EDITOR.md plus the deck's field sizes (icon ids 23 bytes, 6 keys per hotkey). |
| `Layouts/IconFile.cs` | `DPI1` checks and ids (`i-` + 10 bytes of SHA-256); `tests/icons/` good and bad. |
| `Layouts/LayoutSync.cs` | The decision table on every `LayoutState` and user action; send (Begin, pages, Commit, each followed by `Ping` and its ack, LINK.md rule 7; success = `LayoutState` with id and revision); missing-icon upload (4 096-byte chunks, confirmed the same way; refused icons not retried on that link); pull (pages one by one, then icons the app lacks; 15 s per answer); conflicts; progress; known decks and names. One loop, no locks. |
| `Editor/EditorBridge.cs` | The JSON bridge of EDITOR.md, independent of WebView2: strict params (unknown/missing/wrong type → `bad_request`), no events before `app.info`, `Reset` when the page reloads. |
| `Editor/EditorOrigin.cs` | The editor's origin and the `DECKPULT_EDITOR_URL` rules. |

Choices where EDITOR.md leaves room:
- A transfer is bound to the link session (token) it started on. If the deck's best link changes, or the deck restarts
  its session, it fails (`link`) and starts again on the next `LayoutState` on the new link.
- After a failed send or pull, a `LayoutState` on the same link does not start it again (no loop); a new link (reconnect)
  or the user's "Send" / "Resolve" does; `layout.save` never does. Icon uploads do not change the state; a failed one is
  not retried on that link, and neither is an icon the deck still lists as missing after all its chunks were confirmed.
  `STORAGE_FULL` shows as `synced` with error `storage_full`.
- `layout.save` keeps the app's `layoutId` and `revision`. A new document without a UUID (or with `default`) gets one
  and revision 0; a save naming another `layoutId` than the stored one is refused (`invalid_layout`: the editor missed
  a pull). An edit saved during a pull wins: the pulled layout is not stored and the table decides again (usually
  `conflict`).
- `layout.resolve` works with or without a conflict, and when the deck is not connected (then on the next connection);
  `busy` while a send or pull runs. `layout.send` during a conflict is `busy`; during a send it runs after it.
- Default name: "DeckPult " and the last four digits of the device id in upper case (`shell.deck.default_name`).
- The document folder is roaming (`%APPDATA%\DeckPult`, as EDITOR.md says); keys, host id, logs and the WebView2 data stay
  in `%LOCALAPPDATA%\DeckPult`.

**Editor window** (`src/DeckPult.App/EditorWindow.xaml.cs`): WebView2 with `SetVirtualHostNameToFolderMapping` of
`editor\` next to `DeckPult.exe` on `https://editor.deckpult.invalid/` (other origins denied), user data in
`%LOCALAPPDATA%\DeckPult\WebView2`. Messages only from the editor origin's main frame (`CoreWebView2.WebMessageReceived`
plus a check of `Source`); other navigation (frames too), new windows, downloads and permission requests are refused;
every `http(s)` request to another host is answered 403; SmartScreen look-ups, autofill and password saving are off.
Developer tools, the context menu and browser keys exist only in debug builds, and so does `DECKPULT_EDITOR_URL`
(`http://localhost:<port>` or `http://127.0.0.1:<port>` only, e.g. Vite's dev server). Without the WebView2 runtime
(it ships with Windows 11 and current Windows 10) the window says so instead of crashing. Closing hides the window
first and closes it two seconds later, so the editor's last save (half a second after the last change) arrives.

**Bundling.** The build copies `editor/dist` (from `npm ci && npm run build` in `editor/`) to `editor\` in the output
when it exists. Without it the app builds, and its editor window says "The editor is missing from this build." CI
builds the editor first.

**Dependency.** `Microsoft.Web.WebView2` (WebView2Loader.dll and the managed wrappers), BSD-3-Clause-style licence
from Microsoft (`LICENSE.txt` in the package; `NOTICE.txt` lists Antlr3.Runtime and StringTemplate4, both BSD-3-Clause):
GPL-3.0-compatible. The WebView2 runtime is part of Windows and is not shipped with the app.

## Link layer (DeckPult.Core, platform-neutral, tested on macOS/Linux)

| File | What |
|---|---|
| `Link/SessionCore.cs` | The session of LINK.md as a pure state machine (times passed in). |
| `Link/HostSession.cs` | Drives one `SessionCore` over one `IEnvelopeChannel` with a `TimeProvider`; one loop, no locks. |
| `Link/DeckRegistry.cs` | One entry per `device_id`; best link USB → Bluetooth → Wi-Fi, failover, `SendAsync`, `MessageReceived`. |
| `Link/IEnvelopeChannel.cs` | The transport seam (USB, Bluetooth, Wi-Fi), with a per-transport write timeout. |
| `Usb/UsbFrames.cs` | CRC-32, COBS, streaming frame decoder with a fixed 33 KB buffer (oversized frames are never buffered). |
| `Usb/SerialEnvelopeChannel.cs`, `Usb/UsbLinkManager.cs` | Envelopes over a serial stream; port policy (VID 0x303A only, busy and silent ports retried every 5 s, ports that never said Hello left alone until re-plugged, sleep/resume). |
| `Bluetooth/BluetoothPlatform.cs` | Service/characteristic UUIDs and the platform seam: `IBluetoothProvider` (paired decks with the service, change notifications, open), `IBluetoothConnection` (one awaited write without response per piece, ATT MTU). |
| `Bluetooth/BluetoothEnvelopeChannel.cs` | The USB frames over RX/TX: pieces of at most ATT MTU - 3 (re-read per piece), the USB decoder for incoming pieces (non-frames ignored), at most 64 decoded envelopes waiting, one frame written at a time. |
| `Bluetooth/BluetoothLinkManager.cs` | One session per connected deck: opens like USB (Ping seq 1 each second); no Hello in 5 s → unsubscribe, retry after 30 s or on reconnect; a link that worked and died while the system kept the connection → retry after 5 s; disconnect, adapter off, sleep → let go. Never throws into the app. |
| `Wifi/WifiCrypto.cs` | "DPW1" handshake, HKDF-SHA256, AES-256-GCM packets with strict counters. |
| `Wifi/WifiLinkServer.cs`, `Wifi/WebSocketUpgrade.cs` | WebSocket server on a plain `TcpListener` (see below). |
| `Wifi/WifiHost.cs` | Listener + mDNS only while at least one deck has a link key (retried every 15 s if it cannot start or fails); drops Wi-Fi links whose key was deleted. |
| `Wifi/LinkKeyStore.cs` | Per-deck link keys through an `ISecretProtector`, host id file. |
| `Wifi/WifiSetup.cs`, `Wifi/LocalAddress.cs` | Sends `WifiConfig` over USB/Bluetooth only (SSID 1–32, password ≤ 64 UTF-8 bytes; a failed send keeps the previous key); picks the LAN address, skipping virtual adapters. |
| `Link/Utf8Text.cs` | Cuts `HelloAck.host_name` / `app_version` to the deck's field sizes (63 / 23 bytes) at a character boundary. |

`src/DeckPult.Windows/` (net8.0-windows10.0.17763.0) holds what only Windows has: COM ports through
SetupAPI/cfgmgr32/kernel32 (no System.IO.Ports, whose event thread throws on surprise removal), DPAPI for the current user,
and mDNS through the DNS-SD API in `dnsapi.dll` (`DnsServiceRegister`, documented for Windows 10 desktop apps; the app
logs it and decks fall back to `WifiConfig.host_address` if the export is missing), all plain P/Invoke; and Bluetooth
through WinRT (below).

**Bluetooth.** `WindowsBluetooth` watches the GATT service interfaces of the data service
(`GattDeviceService.GetDeviceSelectorFromUuid`, `DeviceInformationKind.DeviceInterface`): only decks the user paired in
Windows Settings. It never scans for advertisements and never pairs. Per deck it holds a `BluetoothLEDevice` for
`ConnectionStatusChanged` and `GattServicesChanged`, and follows the radio state. `GattDataConnection` opens only while
Windows reports the deck connected: a `GattSession` (for `MaxPduSize`; `MaintainConnection` is left alone), the service
found with `BluetoothCacheMode.Uncached` (handles may move after a firmware update) and opened with
`GattSharingMode.SharedReadAndWrite`, RX and TX likewise uncached, then the TX CCCD set to Notify. RX pieces are written
with `WriteWithoutResponse`, each awaited. Disconnect, services changed or a closed session end the link; disposing
unsubscribes (while still connected) and disposes service, session and device on every path. The HID service is never
touched, so the system's keyboard connection stays. The WinRT projection comes from the Windows SDK version in the TFM
(`Microsoft.Windows.SDK.NET.Ref`, restored automatically; see the PR for its licence question).

**USB.** Ports are opened with DTR asserted before RTS and both kept high (RTS high with DTR low resets an ESP32
USB Serial/JTAG); on close RTS drops before DTR. Opening and all I/O run off the UI thread.

**Wi-Fi server: why no Kestrel.** ASP.NET Core (MIT) would need the ASP.NET Core runtime next to the desktop runtime
(or ~20 MB more self-contained), and `HttpListener` needs a URL reservation (admin) to listen beyond localhost. The deck
needs one GET with an upgrade, so `WifiLinkServer` reads at most 8 KB of request head, accepts only `GET /deck`
without `Origin`, answers 101 and hands the stream to `WebSocket.CreateFromStream` (in the base library). No admin
rights, no new dependency; the small HTTP part is strict and covered by tests. Port 47800, else 47801–47809, else any.
Limits: 8 unauthenticated connections, 5 s to authenticate, 33 040-byte packets. There is no unencrypted mode.

**Files** in `%LOCALAPPDATA%\DeckPult\`: `host-id` (UUID), `link-keys.json` (DPAPI-protected keys),
`logs\deckpult.log`, `WebView2\` (the editor's browser data); in `%APPDATA%\DeckPult\`: `decks\`, `icons\`. Logs never
contain keys, passwords or message contents, and of layouts only ids, revisions and counts (text actions may hold secrets).

**Windows Firewall.** The first time a deck gets Wi-Fi, Windows may ask whether DeckPult may communicate on networks.
Allow **private** networks (that is where the deck is); public is not needed. If the prompt was dismissed, allow
`DeckPult.exe` under *Windows Security → Firewall & network protection → Allow an app through firewall*. Without it the
deck stays on "Looking for this computer…".

## Layout

| Path | Target | What |
|---|---|---|
| `src/DeckPult.Protocol/` | net8.0 | Protocol messages. `Generated/` is written by `scripts/gen-proto.sh`; never edit it. |
| `src/DeckPult.Core/` | net8.0 | Platform-neutral logic: `Strings` (i18n), link layer, layouts, editor bridge (above). |
| `src/DeckPult.Windows/` | net8.0-windows10.0.17763.0 | Windows platform code (COM ports, DPAPI, DNS-SD, WinRT Bluetooth). No WPF; builds on macOS too. |
| `src/DeckPult.App/` | net8.0-windows10.0.17763.0 | WPF app: tray icon (WinForms `NotifyIcon`), Wi-Fi set-up window, editor window (WebView2). Output: `DeckPult.exe`. |
| `tests/DeckPult.Tests/` | net8.0 | xUnit: protocol fixtures, link vectors (`tests/link-vectors.json`), sessions, registry, serial over an in-memory stream, Bluetooth over a fake GATT deck, Wi-Fi end to end on loopback, i18n; layouts against an in-memory deck that follows EDITOR.md (every row of the table, icons, pull, failures, conflicts, store damage, bridge) and end to end against `tools/virtual-deck` over loopback Wi-Fi (skipped unless node and a built virtual deck are found: `npm ci && npm run build` in `tools/virtual-deck`). No fixed sleeps: the sync tests run on a fake clock and wait until the sync loop is idle. Runs on macOS/Linux too. |
| `tests/DeckPult.Windows.Tests/` | net8.0-windows10.0.17763.0 | xUnit against a real Windows: commands in `cmd.exe`, CPU and memory, volume (put back afterwards). Elsewhere it builds and its tests do nothing. |

`i18n/` at the repo root is the only source of the UI strings: `DeckPult.Core` embeds `i18n/*.json` as resources at
build time, no copies are committed here. Language: the Windows display language if a catalog exists for it
(`de-AT` → `de`), otherwise English; a key missing in that language falls back to English, then to the key itself.

`global.json` pins the .NET 8 SDK (any 8.0.x feature band, no prereleases). `Directory.Build.props` turns on nullable
and warnings-as-errors for all projects; the generated protobuf code is marked `<auto-generated>` and is exempt.

## Commands

Run from `app-windows/`:

```sh
dotnet build DeckPult.sln -c Release      # all projects, incl. the WPF app (EnableWindowsTargeting)
dotnet test  DeckPult.sln -c Release      # all tests
dotnet run --project src/DeckPult.App     # Windows only: starts the tray app
```

The WPF project needs Microsoft's official .NET SDK, which ships the Windows Desktop SDK on every OS (that is what
`actions/setup-dotnet` and the Windows installer give you). **Homebrew's `dotnet@8` is source-built and does not include
it**, so with Homebrew only the non-WPF projects build (`DeckPult.Windows` included); test them directly:

```sh
export DOTNET_ROOT=/opt/homebrew/opt/dotnet@8/libexec PATH="/opt/homebrew/opt/dotnet@8/bin:$PATH"
dotnet test tests/DeckPult.Tests -c Release
```

Build output goes to `bin/` and `obj/` in each project (gitignored).
