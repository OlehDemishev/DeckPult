# app-windows/
.NET 8 + WPF tray shell: transports (serial, WinRT BLE GATT, WebSocket), action runner + allowlist, foreground-app watcher,
macro recorder, esptool flasher, WebView2 hosting the shared editor. Unsigned in v1. Owner: Opus.
Tested on the owner's Windows laptop over OpenSSH; CI builds on windows-latest.

Phase 2 state: the app finds decks over USB, Bluetooth and Wi-Fi ([docs/LINK.md](../docs/LINK.md)), runs
Hello/HelloAck/Ping/Pong with them and lists them in the tray menu (link name, "firmware update needed"), with a Wi-Fi
set-up window per deck that has USB or Bluetooth. Bluetooth stays provisional until risk test R1 passed on a board.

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
`logs\deckpult.log`. Logs never contain keys, passwords or message contents.

**Windows Firewall.** The first time a deck gets Wi-Fi, Windows may ask whether DeckPult may communicate on networks.
Allow **private** networks (that is where the deck is); public is not needed. If the prompt was dismissed, allow
`DeckPult.exe` under *Windows Security → Firewall & network protection → Allow an app through firewall*. Without it the
deck stays on "Looking for this computer…".

## Layout

| Path | Target | What |
|---|---|---|
| `src/DeckPult.Protocol/` | net8.0 | Protocol messages. `Generated/` is written by `scripts/gen-proto.sh`; never edit it. |
| `src/DeckPult.Core/` | net8.0 | Platform-neutral logic: `Strings` (i18n), link layer (above). |
| `src/DeckPult.Windows/` | net8.0-windows10.0.17763.0 | Windows platform code (COM ports, DPAPI, DNS-SD, WinRT Bluetooth). No WPF; builds on macOS too. |
| `src/DeckPult.App/` | net8.0-windows10.0.17763.0 | WPF app: tray icon (WinForms `NotifyIcon`), Wi-Fi set-up window. Output: `DeckPult.exe`. |
| `tests/DeckPult.Tests/` | net8.0 | xUnit: protocol fixtures, link vectors (`tests/link-vectors.json`), sessions, registry, serial over an in-memory stream, Bluetooth over a fake GATT deck, Wi-Fi end to end on loopback, i18n. Runs on macOS/Linux too. |

`i18n/` at the repo root is the only source of the UI strings: `DeckPult.Core` embeds `i18n/*.json` as resources at
build time, no copies are committed here. Language: the Windows display language if a catalog exists for it
(`de-AT` → `de`), otherwise English; a key missing in that language falls back to English, then to the key itself.

`global.json` pins the .NET 8 SDK (any 8.0.x feature band, no prereleases). `Directory.Build.props` turns on nullable
and warnings-as-errors for all projects; the generated protobuf code is marked `<auto-generated>` and is exempt.

## Commands

Run from `app-windows/`:

```sh
dotnet build DeckPult.sln -c Release      # all five projects, incl. the WPF app (EnableWindowsTargeting)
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
