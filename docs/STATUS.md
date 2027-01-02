# Status

<!-- summary:start -->
**Stage:** preparing the first Mac release 0.1.0; a local signed build of it runs on the Mac mini. Phases 0–5 are in `main`; the
ESP32-2424S012 never ran yet
**Updated:** 2027-01-02

**Now:**
- First Mac release, `docs/LEFT-MAC.md`: everything an agent can do is done
- The installed app is a local 0.1.0 build of `main` (pull/115, installed 2027-01-02); the ES3C35P runs the firmware of pull/97, the 7B that of pull/76
- Windows app: every item of `docs/LEFT-WINDOWS.md` is in `main` (pull/100–113), checked by tests, not used on a real laptop
- Questions of Claude, Codex and Antigravity on the deck, Mac and Windows (pull/114); the installed Mac app has them

**Next:**
- Oleh's part of `docs/LEFT-MAC.md`, then publish 0.1.0 (the build then includes the above)
- Hardware check of the ESP32-2424S012 when it is connected
- Chosen on 2027-01-02: Claude and Smart home keys on the main page of Oleh's deck; first real trial of Claude's questions
  (accessibility mode); web flasher on GitHub Pages

**Needs Oleh** (hand checks, one list):
- 🔧 Release: firmware key, "Developer ID Application" certificate and `notarytool store-credentials`, vulnerability reporting
  and Dependabot on GitHub, USB product ID from Espressif (docs/LEFT-MAC.md)
- 🔧 In the app: connect the deck once in System Settings > Bluetooth; menu panel, Settings, a deck key; "next" on the side
  strips; the "open application and switch page" key; approve a Claude request from the panel
- 🔧 New (the time in the status bar is confirmed, 2027-01-01): Settings > Decks: "Show the time while asleep" (needs a
  sleep time) and "Dim at night"; the window management pack
- 🔧 Plug in the ESP32-2424S012 (USB-A – USB-C cable). With other devices: 7B on USB, two computers on Bluetooth, web deck and
  iPad app, Matter, web flasher
- 🔧 Windows: run `scripts\package-windows.ps1` on a PC with Microsoft's .NET 8 SDK, then look at every window there
- 🔧 Agent questions: an Antigravity question on the deck; Codex permission request, trusting
  the hooks in `/hooks` first (never run live)
- Send Tuya the request for an own client id (draft at the end of `docs/TUYA-KEYS.md`)
- Before the web flasher page goes public on GitHub Pages: a separate "yes"
- Free space on the Mac mini went between 6 and 14 GB on 2027-01-01; builds need 10
<!-- summary:end -->

## 2027-01-02 — Oleh's answers to the open choices (branch `chore/record-open-choices`)

Done: Oleh chose, one question at a time:
1. Web flasher page: GitHub Pages. Publishing it still needs its own "yes".
2. Lamps from the phone while the computer is off (open in D-090): yes, after the release.
3. Appointments in the deck's calendar: yes, after the release.
4. Claude's accessibility mode: DeckPult may switch it on by itself, only while a question waits.
5. Main page of Oleh's deck: add both the Claude and the Smart home key.
6. Tuya: ask for an own client id (option B of `docs/TUYA-KEYS.md`). Oleh sends the request.

Checked: documentation only, no project checks run locally.
Left: nothing built, published, sent or changed on a deck. `docs/LEFT-MAC.md`, D-075, D-090 and `docs/CLAUDE-QUESTIONS.md`
("Open") still call choices 1, 2 and 4 open.

## 2027-01-02 — Updated Mac app installed (branch `docs/installed-questions`)

Done: on Oleh's word, the local signed 0.1.0 of `main` (pull/115) replaced the app in `~/Applications`. The old app and its
data are in `~/Library/Application Support/DeckPult-backup-2027-01-02-0.1.0`. Nothing flashed, no agent settings changed.
Checked: signature verifies; the app and its plugin host start; the ES3C35P is connected over USB and Bluetooth.
Left: no question was shown on the deck with this build.

## 2027-01-02 — Windows app and agent questions merged (branch `docs/windows-merged`)

Done: pull/104–114 are in `main`, in order. GitHub closed pull/105 when the branch under it was deleted; it was reopened on
`main` and passed again. One rerun on pull/107: "Mac release build" was never given a runner.
Checked: every CI job on every PR passed before its merge. Nothing new was looked at on the RedmiBook or a deck.
Left: the Windows windows and `package-windows.ps1` have not run on a real PC; Codex hooks have not run live.

## 2027-01-02 — Questions of Claude, Codex and Antigravity on the deck (branch `feat/agent-questions`)

Done: one model in the plugin for the three agents; Codex permission requests answered from the deck; Antigravity and
Claude Code questions shown with "Open app" (Mac and Windows); hook snippets for Codex and Antigravity in the editor.
Table of what works per agent: docs/CLAUDE-QUESTIONS.md, "Other agents".
Checked: plugin, editor, Mac and Windows core tests; one real `agy` run for the payload. Codex not run live; nothing seen
on a deck.
Left: Codex live; Antigravity permission prompts (no hook); answering Claude's box on Windows.

## 2027-01-02 — Icon and packaging for Windows (branch `feat/windows-package`)

Done: the app's own icon (tray and exe); `scripts/package-windows.ps1` builds a self-contained folder and zip with its own
Node.js 24.24.0, the web deck and optionally firmware, board images and esptool 5.7.0. Claude's questions (module 12) are
left out, reason in docs/LEFT-WINDOWS.md.
Checked: PowerShell parses the script on the RedmiBook; it was not run (no .NET SDK there).
Left: run it once, which needs Microsoft's .NET 8 SDK on a Windows computer.

## 2027-01-02 — Web deck on Windows (branch `feat/windows-web-deck`)

Done: the app serves the web deck's page on the Wi-Fi port, invites a phone or tablet with a QR code, and presses the keys
of decks without USB or Bluetooth. New dependency: QRCoder 1.6.0 (MIT).
Checked: tests of the server rules, the code, key strokes and pages. Not tried with a phone; no key was pressed on Windows.
Left: packaging (module 13) puts the page next to the app; Windows may ask to allow it through the firewall.

## 2027-01-02 — DeckPult on a new board from the Windows app (branch `feat/windows-board-setup`)

Done: the Mac app's flasher and window, ported: `boards\` and `tools\esptool.exe` next to the app; the app lets go of
ports without a deck while esptool works.
Checked: tests with a fake esptool. No board was written from Windows.
Left: packaging (module 13) puts the images and esptool next to the app.

## 2027-01-02 — Firmware update from the Windows app (branch `feat/windows-firmware`)

Done: the Mac app's updater, ported: reads `firmware\*.dpfw` next to the app, sends it over USB only, says how it went;
in Settings (Decks) and in the tray menu.
Checked: tests with a fake deck. No real deck was updated from Windows.
Left: the packaging step (module 13) has to put the update files next to the app.

## 2027-01-02 — First-run guide on Windows (branch `feat/windows-guide`)

Done: three steps as on the Mac (deck, Bluetooth, ready-made pages); opens once, and again from Settings.
Checked: CI builds it; the window was not looked at.
Left: the "is the board new?" button comes with module 10.

## 2027-01-02 — The tray menu on Windows (branch `feat/windows-tray`)

Done: per deck brightness, pages follow apps and "Show page"; "Smart home" in the menu; the brightness sliders in Settings
send when let go.
Checked: CI builds it; the menu was not looked at.
Left: nothing of the module.

## 2027-01-02 — The other Settings sections on Windows (branch `feat/windows-settings-rest`)

Done: tabs for pages by app, plugins and approved commands; the app can open smart home and the ready-made pages in the editor.
Checked: engine tests and translations; CI builds the window. The window was not looked at.
Left: nothing of the module.

## 2027-01-02 — Weather panel from the Windows app (branch `feat/windows-weather`)

Done: the weather service of the Mac app, ported, with a Weather tab in Settings and a tray entry.
Checked: tests in CI with a fake Open-Meteo. The window was not looked at; no deck.
Left: a city chosen on Windows and a swipe down on a deck.

## 2027-01-02 — Live preview values and system-media on Windows (branches `feat/windows-live-tiles`, `feat/windows-system-media`)

Done: the editor's preview in the Windows app shows what the computer shows on the deck (`tiles.get`). `system-media` reads
volume, microphone, swap, graphics, network, the busiest program and what plays through one PowerShell that stays open, and
presses the media keys.
Checked: on the RedmiBook the PowerShell helper answered every reading (volume set to the level it had); the media keys and
the microphone switch were not pressed. Tests in CI; none were built on the Mac (disk below 10 GB).
Left: a look at the values on a deck.

## 2027-01-02 — Settings window in the Windows app (branch `feat/windows-settings`)

Done: a Settings window with General (open at login, language, version and update check, data folder) and Decks (screen
settings, name, screen off and wake, pages follow apps). One copy of the app at a time. "Follow apps" is `SetFollowsApps`.
Checked: `DeckPult.Tests` on the Mac; CI builds the window on a Windows server. Nobody has looked at it.
Left: looking at it on the RedmiBook, which has no .NET 8.

## 2027-01-02 — Screen settings of decks in the Windows app (branch `feat/windows-deck-screen`)

Done: the logic of the Mac app's screen settings, ported: brightness, sleep, colours (also as Windows or on a schedule), the
deck's colour key, night dimming, the clock, the language; `light` for the editor's preview. No window to change them yet.
Checked: `DeckPult.Tests` on the Mac; CI builds and tests on a Windows server. Not with a deck.
Left: the Settings window (next).

## 2027-01-02 — What the Windows app lacks (branch `docs/windows-gaps`)

Done: Oleh gave the word for Windows; the two apps compared by code; the list in order is `docs/LEFT-WINDOWS.md`.
Checked: reading the code only.
Left: everything on the list.

## 2027-01-01 — New build installed, ES3C35P flashed (branch `docs/installed-clock`)

Done, at Oleh's word: the app in `~/Applications` replaced by a signed local build of `main`; the ES3C35P flashed with it, no full
erase. Before that, the old app, its data and the whole flash of the deck were copied to
`~/Library/Application Support/DeckPult-backup-2027-01-01-0.1.0`.
Checked: signature; the app's log shows the deck linked over USB and over Bluetooth. The screen was not seen.
Left: the esptool reset did not reach the running firmware; opening its port at 1200 baud and dropping DTR did.

## 2027-01-01 — SPEC gaps for the Mac and the boards, window review (branches `feat/window-pack`, `feat/night-dimming`, `feat/deck-clock`, `fix/mac-windows`)

Done: window management pack; night dimming per deck; the computer tells the deck the time (D-094), status bar clock and clock
screensaver; in the editor the deck name is no longer cut at the smallest window; window pictures now include Settings and the
menu panel; a narrower Decks icon.
Checked: Mac tests, editor, virtual deck, simulator and C++ fixtures, firmware for the three boards, translations; pictures of the
editor (mock app), the Mac windows (a sandboxed copy without USB or Bluetooth) and the simulated deck. Not in the installed app.
GitHub often had no macOS runner that day (also on `main`): where a job never started, `swift test` and
`scripts/release-mac.sh 0.0.1` were run here instead.
Board: only the ES3C35P was on USB. It was not flashed: the installed app holds its port and does not send the time yet, so the
new firmware would show nothing new. The ESP32-2424S012 was not connected; its hardware check is still open.
Left: not built from SPEC v1 and why: `claude_status` and `photo` screensavers (nothing carries their content to the deck);
switching computers by swipe or automatically (D-022: swipe down is the weather panel, "automatic" has no decided signal);
GitHub preset gallery (publishing). Seen, not changed: the permission rows place their button differently with and without a state.

## 2026-12-30 — Ready for the first Mac release, issue 91 (branch `claude/finish-mac-4184b0`)

Done: the app remembers the decks that answered over Bluetooth and asks for them itself while macOS does not list them; a deck
that refuses to pair is forgotten. The guide says that the cable works instead of waiting for Bluetooth. `docs/LEFT-MAC.md`,
release notes `docs/releases/0.1.0.md` (used by the release script), install text in `README.md`, the web deck added to the
security audit (the two open smart-home findings were already fixed).
Checked: `swift test` (287 tests), editor check and tests (263), plugin host (106, 7 skipped), translations;
`scripts/release-mac.sh 0.1.0 --local` with its own checks of the image; installed on the Mac mini, the ES3C35P linked over USB.
Left: the reconnect was not tried on the deck: the installed app never saw it over Bluetooth, so it has to be connected once by
hand. Which notice Oleh meant in issue 91 is taken to be the guide's Bluetooth step. No firmware in this build (no release key).

## 2026-12-30 — The stack pull/80–84 checked, and a real installation on the ES3C35P (branch `docs/stack-checks`)

Done: `main` carried up the stack; an app over a link that is not the active computer no longer sends live values (pull/82).
pull/55 merged.
Checked on the combined top: i18n, board profiles, virtual deck, editor, plugin host, web flasher, `swift test`, simulator with C++
fixtures, firmware for all boards. On the ES3C35P: the firmware of pull/83; a script on USB as a second computer beside the app on
Bluetooth; two identical full flash copies, then the app's own `BoardFlasher` (it refused the known deck first, then erased and
installed), Hello as a new board with the default layout; the copy written back and compared, Oleh's layout read back the same.
The web flasher was compared, not run (the browser needs a person to choose the port): same images, offset 0, full erase, 460800 baud.
Left: after a board was "new" for a while, the Mac does not reconnect over Bluetooth by itself; USB works. Together with the
app's needless Bluetooth notice it is an issue: https://github.com/OlehDemishev/DeckPult/issues/91. The merges were not made: auto mode
blocked them until Oleh allowed it in the session; pull/80–84 were then merged in order. pull/92 (a hardware check no
longer holds a merge; hand checks are listed here) came in meanwhile. The deck
runs the firmware of pull/83 with the noise fix only in the app, which is not installed. Once the Mac failed to re-enumerate the
board when it entered its loader (the hub disabled the port; a replug helped). Two real computers, sleep and wake, and the memory
of the ESP32-C3 were not tried.

## 2026-12-30 — The open page is kept, checked on the ES3C35P (branch `feat/deck-keeps-page`)

Done: the firmware of pull/89 is on the ES3C35P, after a copy of its flash; written and compared.
Checked on the board over USB by the orchestrator session, at Oleh's word ("flash it and check it", by voice), without a look at the
screen: the board's own log named the page it built. An edited layout keeps the open page, twice in a row and with the pages in
another order; a deleted open page and another layout lead to the start page. Oleh's layout was put back and read back the same.
Left: the way back out of folders was tested in the simulator only (it needs a touch). The 7B was not flashed.

## 2026-12-27 — The boards stay on the open page while a layout is edited (branch `feat/deck-keeps-page`)

Done: after a new revision of the same layout a board keeps the page it shows and the way back out of folders; before, it went to the
start page every time, which the automatic sending of pull/88 would do on every change. A page that is gone, and another layout, still
lead to the start page. The virtual deck and the iPhone app did this already.
Checked: simulator and C++ tests (148, one new); firmware builds for all three boards.
Confirmed by Oleh on 2026-12-27 in the installed app: building a page by dragging (pull/88). This firmware is not part of that.
Installed: the app 0.0.15, signed, on Oleh's Mac with copies of the old app and data; the ES3C35P linked over Bluetooth.
Pull/88: GitHub had no Mac for the iPhone and Mac release jobs; both passed locally on the same commit, so it was merged.
Left: 🔧 not on a board yet. Live values are cleared until the computer sends them again, as before.

## 2026-12-27 — Building pages by dragging (branch `feat/editor-drag-build`)

Done: the editor works like Ulanzi Studio, at Oleh's request. A searchable list of actions on the right (keys, computer, pages and
folders, live tiles, plugins, installed applications) is dragged onto the deck; on a tile it replaces the action. Tiles of any size make
way for a moved or resized one. A tile goes to another page through the page list or a folder tile, and takes its computer action along.
"New folder" makes its page with a way back. Changes go to the deck on their own about a second after the last one (D-093).
Checked: editor 262 tests, check and build; web deck check and tests; translations; in a browser with the mock
app: 7B landscape, ES3C35P portrait, round deck; drag, make way, replace, folder, page list, Escape.
Pull/87: the Mac release job got no runner on GitHub; the same script had passed locally, so it was merged.
Left: not tried in the installed app or on a real deck. The boards jump to the start page after every sent change; that needs a
firmware change (next branch). No rearranging by finger on the iPhone or iPad yet.

## 2026-12-27 — Keep the permissions over an update (branch `feat/stable-signature`)

Done: `scripts/release-mac.sh <version> --local` signs with the "Apple Development" certificate in the keychain, found by itself; ad hoc
with a warning when there is none. Releases (Developer ID, or unsigned) are made as before. Cause: the installed 0.0.14 is signed ad hoc,
so its Accessibility entry fitted an earlier build only, and the keys of the iPhone deck did nothing. When macOS refuses a key press,
the menu bar icon now shows the orange dot and the panel says why, with a button to System Settings.
Checked: two builds of different code with `--local`: `codesign --verify --deep --strict` passes, their requirements are the same for the app
and for Node.js and name no cdhash, and the second build meets the requirement of the first. Without a certificate the command warns
and signs ad hoc. All Mac app tests, editor check and tests, translations. pull/86 was merged with two CI jobs that GitHub gave no
computer; both were run on the Mac (tests and build of the iPhone app, Mac release build), without starting the released app.
Left: not installed. The installed app also has pull/80, which is not in `main`: the next build for Oleh's Mac has to contain it. The deck
itself does not show a refused key: the protocol has no message for it. A script of the user that fails for the same reason
(`claude-say.js`) only gives an exit code, so it does not show the notice; the next refused key does. The notice was not seen on a
screen yet.

## 2026-12-27 — Native deck app for iPhone and iPad (branch `feat/ios-app`)

Done: `app-ios/`, a SwiftUI app after the mock-up Oleh approved: pairs with the QR code of the Mac app, pages, folders that open out
of their tile, dials, volume strip, dark and light, Claude's questions, list of pages, settings, dark screen. Own arrangement for
iPad and iPhone in both orientations. Handshake and encryption moved into `DeckPultWire`, shared by both apps; no protocol change.
Copying pages in the editor keeps a page of one widget (the calendar) over the whole screen; it became one small tile before.
Checked: 17 tests on the Mac, five of them against the Mac app's real Wi-Fi server and registry (pairing key, pages, icon, live values, keys, swipes,
reconnecting, a wrong key, a question); build for iOS 27.3, unsigned; pictures of all 14 pages of Oleh's layout at six screen sizes, with
made-up values. Mac app, editor and translation checks pass.
Installed on Oleh's iPhone 17 Pro Max (iOS 27.4) the same day, signed with their team's existing profile (valid until 2027-12-21).
It connected at 15:44 by the QR code and took 15 pages; Oleh confirmed it on the screen ("на экране ок"). All 135 tiles of the 7B are there, with their 51 actions.
Left: finding the computer by Bonjour is untested. For use outside
the home network: `Pairing` keeps one host, `HostFinder` knows only Bonjour, and `HostAddress.excludedPrefixes` leaves out `utun`,
so an address in a VPN is never offered. Put off by Oleh on 2026-12-27 ("only at home for now"); options for later:
Tailscale, or a relay of our own before a public release. App Store release not prepared. No weather panel, no music keys. Copies of pages
made before keep the small calendar.

## 2026-12-27 — An iPad or phone as a deck (branch `feat/web-deck`)

Done (D-090, D-091): the Mac app serves the page of `deck-web` and pairs it with a QR code (menu bar panel, or Settings, Decks). It shows the same
pages, tiles and live values as a board, with swipes that follow the finger, folders that grow out of their tile, dials and long
presses. The computer presses the keys, from the pages it sent itself. A web deck always takes its pages from the computer, so an
old open page cannot overwrite newer edits. "Forget deck" works while it is connected. The protocol did not change.
New dependency: `@noble/ciphers` 2.5.0 (MIT), because a page over HTTP has no WebCrypto.
Checked: virtual deck 154 tests, web deck 10, editor 251, plugin host, all of `swift test`, translations. The real app code with a
separate data folder and the page in macOS WebKit, at the sizes of an iPad mini, iPhone 17 Pro Max and iPhone 13 mini: drawing, swipes,
folders, a dial, connecting through the QR code, coming back after a restart of the app, missing code, wrong key.
Fixed on the way: opening the app while it runs (Finder, Spotlight) showed nothing; now it opens the settings. Tried in the
installed app 0.0.14.
Left: a real iPad or phone. That keys arrive in other applications (only the events are tested). No Claude questions, side strips, weather
or full-screen calendar and statistics panels yet. The page cannot keep the screen on: Auto-Lock has to be Never. The Windows app does not
serve it.

## 2026-12-26 — Install from the browser (branch `feat/web-flasher`)

Done: a web page that installs DeckPult on a new board without the app (`web-flasher/`), in English, German and Ukrainian, light
and dark. Same images, order and refusals as in the Mac app; Espressif's esptool-js directly instead of ESP Web Tools (D-075,
proposed). `scripts/build-web-flasher.sh` makes the whole site with the firmware of all three boards. New CI job.
Checked: svelte-check and 13 tests, 8 of them with the real esptool-js against a fake board: good installation, wrong chip, small flash,
busy port, no answer, damaged image, pulled cable, faulty memory. The three complete images also went onto the fake board,
with a matching checksum. The site was built and the page looked at in Chromium at 900 and 375 px. No home folder in the built site.
The editor's and the Mac app's tests pass (the texts are shared).
Left: 🔧 a real board, in Chrome and Edge: resetting into the loader over both kinds of USB, the speed, the restart afterwards.
Browsers other than Chromium only get a text. "Custom board" (D-010, Tier 3) is not part of it. Not published.

## 2026-12-26 — Several computers over Bluetooth at once (branch `feat/several-bluetooth`)

Done: the deck holds up to three Bluetooth connections, each with its own session, reports and data (D-074, proposed). It goes on
advertising only while a paired computer is away or pairing is open, and never beside a connection that has not authenticated.
A computer that connects does not take over from the one in use. A full subscription store no longer unpairs a computer, and a
fourth pairing replaces the oldest bond whose computer is away. Also fixed, from pull/82: a key held while another computer
is chosen is now released on the first one; before, it would have stayed pressed there.
Checked: all 152 simulator tests, among them the new `script_computers_ble_*` and new checks in `link_manager` and `hid_engine`;
the firmware builds for all three boards and their test builds; pictures of both rectangular boards with three computers.
On the 7B: it starts and links to the Mac app 0.0.12 over USB; Oleh confirmed the screen ("На экране ок", 2026-12-26).
Left: 🔧 the Bluetooth driver on a board: pairing the 7B, two real computers at once, reconnecting
after sleep, free memory (above all on the ESP32-C3). The steps are in firmware/README.md. No switching tile, no automatic mode.

## 2026-12-25 — Choose the active computer on the deck (branch `feat/choose-computer`)

Done: when the apps of two or three computers are connected over different links (USB, Bluetooth, Wi-Fi), the pages panel has a key
for each and the status bar names the active one. Key events and keystrokes go to the chosen computer only. The deck remembers the
choice, uses the best other link while that computer is away, and returns to it by itself (D-073, proposed).
Checked: all 150 simulator tests, among them the new `script_computers_*` for the ES3C35P and the 7B and new checks in `link_manager`;
the firmware builds for all three boards; pictures of both rectangular boards.
Left: 🔧 not on a deck yet, and the Bluetooth side needs a second real computer. The deck still holds one Bluetooth connection at a
time, so two computers cannot both be on Bluetooth: next step. The round board's panel was not looked at. No switching tile and no
automatic mode yet. The Mac app does not show that another computer is active.

## 2026-12-25 — Setup guide for the first run (branch `feat/first-run`)

Done: a new user of the Mac app gets a guide in four steps (D-043): connect a deck or install DeckPult on a new board, Bluetooth with
the six-digit code, ready-made pages in the editor, what macOS asks for and why. Bluetooth starts only after its explanation. No step
is forced. People who already have decks do not see it by itself; it is in Settings > General and in the empty menu bar panel.
Checked: `swift test` and the editor tests, all passed; pictures of every step in English, German and Ukrainian, with and without a
virtual deck on a pseudo terminal; these also show the new-board window of pull/80 for the first time.
Left: not clicked through on a Mac that never had DeckPult; the Bluetooth step was not tried with a deck. The Windows app has no guide.

## 2026-12-25 — Set up a new board from the Mac app (branch `feat/flash-new-board`)

Done: Settings > Decks > "Set Up a New Board…" installs DeckPult on a board: choose the board and the port, see what is erased,
follow the progress (D-072). The app checks chip and flash size first, asks again before it erases a deck it knows, and says how
to use BOOT and RESET when the board does not answer. `scripts/build-board-images.sh` makes the complete images;
`scripts/release-mac.sh` puts them and esptool 5.7.0 into the app.
Checked: `swift test` (all passed), with a script in place of esptool for success, wrong chip, small flash, no answer, damaged
image, known deck and interrupted write; ports are free for another program meanwhile (pseudo terminal). The images of all three
boards were built, and esptool finds them valid. i18n and board profiles ok.
`scripts/release-mac.sh 0.0.12` builds the app with esptool (Espressif's signature kept and checked), which starts from the
finished image. The first run found the builder's home folder in the firmware; both firmware scripts now leave it out.
Left: 🔧 no real board was flashed this way. CI builds the app without esptool and images, as it has no PlatformIO. The window was
not looked at on screen.

## 2026-12-25 — Colour key on the deck, and a schedule (branch `feat/appearance-schedule`)

Done, at Oleh's request (D-059): the right side strip has a fourth key, a half circle, that switches between dark and light colours at
once, also without a computer. In the Mac app a deck's appearance is like the Mac, by hand, or on a schedule with two times (which may
go over midnight). With the first or the last, the key on the deck holds until the next automatic change; the settings say so.
Checked: simulator pictures of the 7B and the ES3C35P in dark and light, and its 148 tests; `swift test`; editor tests; translations; the
firmware builds for all three boards.
On the ES3C35P with the app 0.0.11: "on screen ok" from Oleh.
Left: the 7B has the old firmware. Without the app the colours last only until it connects again. Upright
and round decks have no strips, so no key. The Windows app ignores the key and has no schedule.

## 2026-12-23 — Live values in the editor's preview (branch `feat/editor-live-values`)

Done: the editor's preview shows what the computer shows on the deck: the clock, the rings of CPU, memory and SSD, levels as bars,
live labels, icons, colours and the on state. The Mac app remembers the tile updates it sent to each connected deck and forgets
them when the deck does; the editor asks with `tiles.get` and follows `tiles.changed` (docs/EDITOR.md). The protocol and the
firmware did not change. The test `refusalsAndLostLinks` of the firmware update waited only 0.2 s for an answer and failed on
GitHub's busy Macs, on `main` too; it now waits 2 s where the answer is missing.
Checked: editor check, 251 tests and build; `swift test`; translations; the same three pages in the editor and in the simulator,
as the 7B and as the ES3C35P in landscape, in light colours: rings, clock, bars and texts match.
The app 0.0.10 with it runs on Oleh's Mac with both decks linked.
Left: nobody looked at the preview in the installed app yet; portrait, dark colours and a round deck were not compared by picture. The
Windows app sends no values, so its preview stays without them.

## 2026-12-23 — Editor preview in light colours, with the month (branch `feat/editor-preview-light`)

Done: the preview has the colours of the deck it shows, dark or light, and follows a change at once (`Device.light` in the bridge,
from the Mac app's setting; missing = dark, as in the Windows app). A tile with the calendar shows this month, a page-wide one
with year and arrows, a one-cell one the day over the month's name: ports of `deck_theme.c`, `deck_calendar.c` and `month_draw()`.
Checked: editor check, 245 tests (colours compared with the firmware's source) and build; all Mac tests; virtual deck tests; the
same pages in the editor and in the simulator side by side, 7B and ES3C35P, light and dark, with and without a wallpaper.
Left: the clock and the rings are still empty in the preview, they need the live values. Not tried in the installed app.

## 2026-12-23 — Light mode (branch `feat/light-mode`)

Done, at Oleh's request: the deck has light colours (D-058) on every screen: tiles, calendar, weather, overview, questions, pairing,
update. The Mac app's settings offer dark, light, or the same as the Mac for each deck, and follow the Mac when it changes.
Protocol: one optional field, `SettingsUpdate.light`; generated code and fixtures updated.
Checked: simulator (148 tests; pictures on all boards, changed while a question is open), Mac app (256 tests), virtual deck,
generated code, translations, firmware builds for all three boards.
On 2026-12-23 both decks were flashed (whole flash copied first, writing verified) and set to light; the 7B also got the pages Desk,
Computer and Calendar, and with them the app's unsent edit, an empty key "123" on the Claude page. Both link again.
Oleh, 2026-12-23, on both decks: «На экране ок».
Left: speed on the 7B with this look not measured. The editor's preview stays dark, and the Windows app has no switch for it.

## 2026-12-23 — Calendar and statistics of the computer (branch `feat/calendar-and-stats`)

Done, at Oleh's request: folder tiles show live values (D-057). A calendar tile (2 x 2) opens a full page with arrows to the other
months; CPU, memory and disk open a page with all figures. New in `system-media` 0.7.0: disk, graphics, swap, memory and disk in GB,
network speed, uptime, busiest app, calendar; every figure is read once per round, and only changes are sent. The editor can switch
live values on for a folder tile. A picture of a page whose values change keeps for 15 s, so that its folder still opens smoothly.
Checked: simulator (145 tests, pictures on all boards), plugin host (typecheck, 106 tests), editor (check, 220 tests), the plugin's
real readings on the Mac mini, firmware builds for all three boards.
Oleh, 2026-12-23, on the ES3C35P: «На экране ок».
Left: the 7B still has the old firmware. Right after a restart of the deck the first sending of the pages was refused ("LayoutPage
without LayoutBegin", while Bluetooth connected); the second one, after a restart of the app, went through. Cause not looked into.
The editor's preview shows a calendar tile without the month. No appointments: that needs access to the
Mac's calendar. Processor temperature needs administrator rights and is left out.

## 2026-12-23 — Folders grow, and the deck matches the mock-up (branch `feat/folder-grows`)

Done: a folder's page grows out of its tile and shrinks back (D-055), with the page behind darkened; a touch meanwhile is not lost.
Oleh asked why the deck did not look like the mock-up. In the firmware: larger icons on the 3.5" screen, new icons `camera`,
`lightbulb`, `microphone`, `microphone_off`, round side buttons with a longer volume track, the date under a clock in orange, play
and mute keys that light up (D-056). In `system-media`: a clock with the date and a microphone key. The rest is Oleh's own layout:
the wallpaper "graphite" shows through the tiles, and the start page has neither levels nor a clock. A start page "Desk" as in the
mock-up is prepared outside the repository.
Checked: simulator tests (141), editor (check, 220 tests, build), plugin host (typecheck, 104 tests), pictures of the animation and of
the page on all boards in both orientations, firmware builds for all three boards. GitHub runs checks
for pull requests again.
On the ES3C35P, with the measuring firmware: at first the page grew at 33 frames/s, because the new page was built and drawn
meanwhile. Now the animation starts from the pictures and the page is built afterwards; colours are blended once per run of equal
pixels. Result: about 54 frames/s (3-4 dropped of some 20), first frame after 36-70 ms, 130 ms right after a restart. Swipes as before (61).
Then the normal firmware, app 0.0.6 and the page "Desk" went to Oleh's ES3C35P; the app sent the layout (revision 43).
Oleh, 2026-12-23: «На экране ок».
Left: the 7B is not flashed; there the page is uncovered, not scaled.
The microphone key was not confirmed separately on a real microphone. The ESP32-C3 keeps its old page change.

## 2026-12-23 — A look like a watch (branch `feat/watch-look`)

Done: the firmware UI and the editor's preview follow the mock-up Oleh approved (D-054). Black background, large corners,
tiles in a dark tint of their colour and in the full colour while on; levels as rings with the number inside; large digits;
page dots in the status bar; link icons only while no computer is connected; side strips as pills. A key shrinks under the
finger and springs back. Inter (OFL-1.1) and Phosphor (MIT) replace Montserrat and Font Awesome in the firmware and the editor.
Checked: simulator pictures of all three boards (3.5" upright and on its side), panels, a question, a dial; ctest 137 of 137
(geometry files regenerated; the round picture check now looks for the page name, as the background is black); editor check,
220 tests and build, preview looked at in a browser for the three mock decks; firmware builds for all three boards;
translations and board profiles. macOS and Windows apps are unchanged, their tests were not run here.
On the ES3C35P (flashed with Oleh's yes, only the active app slot, whole flash copied first): boots, keeps its layout (revision 42), links
over USB and Bluetooth. Measured with `es3c35p-perf`, which now taps a key too: page swipes about 16.2 ms a frame (61 a second) with
a few frames lost in the first swipe; one frame of a key press takes about 14 ms of work. A press shows only some 12 frames, on average 35 ms
apart: the key moves 3 pixels a side, so probably there is often no new picture to draw.
Oleh confirmed the look on the screen ("на экране ок", 2026-12-23). GitHub ran no checks for this PR; all of them except the Windows tests ran on the Mac.
Left: the rings' animation was not measured. After a restart the board twice did not come back
through a USB hub ("persistent enumeration failures" in the Mac's log) until the cable was plugged in again. Folders do not grow out of their tile yet. No
light look. The mock-up showed the time in the status bar; the deck has no clock, so the bar has none.

## 2026-12-23 — App 0.0.5 installed, ES3C35P flashed (branch `docs/small-deck-confirmed`)

Done: with Oleh's yes, 0.0.5 replaced 0.0.2 on Oleh's Mac, and the ES3C35P got the firmware of the same build (`aa0da3a`). Only the active
app slot was written, so pairing, settings and layout stayed. App, its data and the deck's whole flash were copied first.
Checked: the flash was verified after writing; the deck links over USB and Bluetooth without new pairing and accepted its layout again
(revision 42); the app's data was unchanged after its first start. Oleh confirmed that the deck works.
Left: the 7B is not flashed, no data cable. This firmware has no update key, so the ES3C35P takes updates over the cable only, not from the
app. The setting for Claude's questions stays off.

## 2026-12-23 — "Not connected" readable in the smallest editor window (branch `fix/deck-list-not-connected`)

Done: in a narrow window the list of decks is 16 points wider, "not connected" takes two lines, and the screen size goes when "Bluetooth" needs the room.
Checked: in a browser at 900 × 560 and 1100 × 760 in Ukrainian, at 900 × 560 in German; editor tests.
Left: nothing.

## 2026-12-23 — The firmware's own screens in German and Ukrainian (branch `feat/firmware-languages`)

Done: pairing code, "pairing failed", "no computer", firmware update and "no weather yet" are built into the firmware in English, German and Ukrainian.
The Mac app tells every deck its language when it connects (`SettingsUpdate.language`, a field the protocol already had); the deck keeps it. On
the round screen a long "no weather" text ran over its icon: then the icon is left out.
Checked: simulator on all three screens in both languages (new test, fails on a letter the font lacks) and by eye on the screenshots; 137 simulator
tests, 254 Mac app tests; all three boards build. Image size before and after, bytes: 7B 2,022,912 and 2,023,856; ES3C35P 2,009,840 and
2,010,768; ESP32-2424S012 1,336,416 and 1,337,424 (72 percent of its slot).
Left: not flashed to a deck. A new deck pairs in English until it has met the app once. The labels of the default layout stay English. The Windows
app does not send the language yet.

## 2026-12-23 — German and Ukrainian texts read through (branch `fix/german-ukrainian-texts`)

Done: all 999 texts read in both languages. Ukrainian: one word for the deck ("пульт", used in 72 texts; "дек" in 24 is gone) and one for a session
("сеанс"), Apple's names for the macOS settings ("Доступність", "Автозапуск"), one apostrophe. German: the direct form of address everywhere,
a space before "…". In all languages: the text that said the app cannot update the deck's firmware. Cut-off words in the editor, the menu bar
panel and the Wi-Fi window: shorter words or a layout that gives way. The editor window can no longer be made smaller than its page (900 × 560).
Checked: the editor in a browser in both languages at 1100 and 900 points with a script that looks for cut texts; the Mac windows by measuring
the texts, not by eye; editor, plugin host and Mac app tests.
Left: at the smallest window "not connected" in the deck list is still cut. Matters of taste are listed in the pull request. The firmware's own
screens are always English (next branch).

## 2026-12-23 — Long Cyrillic text in a command widget reaches the deck (branch `fix/widget-text-bytes`)

Done: the Mac app cut a widget's text after 31 characters, but the deck's field has 31 bytes and a Cyrillic letter takes two; the deck dropped the
whole message and the tile stayed as it was. Now the text is cut by bytes, between characters, as in the Windows app.
Checked: a new test with a Ukrainian line; all Mac app tests.
Left: not seen on a deck.

## 2026-12-23 — A device's new name reaches its page on every deck (branch `fix/names-on-every-deck`)

Done: a new name given to a lamp in the "Smart home" window renamed its page only on the deck open in the editor. Now all decks follow; the
others are saved in the app and wait for "Send to deck". This was the second cause of the trouble of 2026-12-22, when a name stayed on the
big deck only; the first, a refused save because of tiles without a size, was fixed in pull/64 (not in the installed 0.0.2 yet).
Checked: a new test that fails with the old code; editor check, all editor tests and build.
Left: not tried in the running app or on a deck.

## 2026-12-22 — Answer Claude's questions through its window (branch `feat/claude-window`)

Done: the part of D-071 that was missing: `ClaudeAppWindow` finds the session in Claude's window, opens it by link and presses the
button. A setting "Show Claude's questions on the deck", off by default. Claude's accessibility mode is on only while a question waits.
Checked: a trial with the real Claude app by a small program (allowed by Oleh); the finished code against a web page in Claude's
place, also with a long page and a minimised window; Mac app tests; the hook's fields.
Left: the finished code has not run with the real Claude app or on a deck. Nothing installed or flashed.

## 2026-12-22 — Claude's questions on the deck (branch `feat/claude-questions`)

Done: D-071. New optional messages `Question` / `QuestionAnswer`; a question panel in the firmware for every screen; the Claude Code
plugin reports the question at the end of a turn and its Status tile turns orange; the Mac app shows it on the decks and passes the
answer on through one interface, `ClaudeWindow`. The virtual deck and the simulator speak the messages. docs/CLAUDE-QUESTIONS.md.
Checked: fixtures in C, Swift, TypeScript and C#; the simulator's 131 tests, with a script of taps on all three boards; virtual deck,
plugin host and Mac app tests (Mac with a stand-in for Claude's window); all three firmwares build. Not on a deck, not with Claude.
Left: the real `ClaudeWindow`. Until Oleh decides how the app may look into Claude's window, it has none and the feature stays off.

## 2026-12-22 — A layout with tiles without a size can be saved again (branch `fix/tile-spans`)

Done: scripts had written the lamp pages of Oleh's small deck without `colSpan` / `rowSpan`. The deck and the editor showed them as one cell, but the
app refused every later save of that deck. Both apps now read a missing span as 1, wherever pages come from. When the app refuses a layout and
the editor finds no problem itself, it shows the app's reason, in the full-width line instead of the toolbar, which cut it off.
Checked: new tests for macOS, Windows (Core, on the Mac) and the editor; the refused document from the backup is accepted now.
Left: in Oleh's installed app from the next build on. That small deck works again since the pages were copied from the big one.

## 2026-12-22 — What the first run on a real Windows laptop found (branch `fix/windows-first-run`)

Oleh's RedmiBook, Russian Windows 11: the app builds and starts there; nobody has looked at its windows yet and no deck was connected to it.
Done: the Claude hook works in Git Bash when the user's folder has letters outside the system's code page (it goes to `~/.deckpult` first; Git's curl
cannot open such a path). A widget command's output keeps letters outside the console's code page ("Grüße, Київ"). The plug-in host retries and
gives up when a connection fails without a "close" event (Node.js 22.23.5 there), so it no longer stays behind. An older link that says Hello late no
longer replaces the newer one, as on the Mac.
Checked on that laptop: all Windows, Core and hook tests; on the Mac: Core, plug-in host and editor tests.
Left: the app in `D:\Apps\DeckPult` there is still the build of c6dfb1a. Hook settings made before keep the old command, which works for most users.

## 2026-12-22 — The newer link of a deck stays (branch `fix/newest-link-wins`)

Done: when a deck is unplugged and plugged in again at once, the Hello of the old link could be handled after that of the new one; the old link then
replaced the new one, closed, and the deck was gone from the app. Now the older link goes. Found by the test
`aDeckWithAnotherProtocolVersionIsUpdatedToo`, which failed in about half of its runs.
Checked: a new test that fails with the old code; the old test 20 times in a row; all app tests (238) on Oleh's Mac.
Left: the Windows app has the same rule (`DeckRegistry.OnEstablished`), not changed here.

## 2026-12-22 — First run of the 7B: jerky and dark (branch `fix/waveshare-7b-display`)

On the board, with `main` at cddad2e: picture, touch controller (GT911) found, USB link to the app up. Oleh: the menu is very jerky; the
brightness was normal on the UART1 connector and dropped a lot after the cable moved to USB. Touch accuracy is not confirmed.
Done, jerky: page pictures move instead of redrawing 1024x600 for every step. A DMA channel copies each frame from PSRAM: by the CPU the slowest
strip took 2082 us of the 1155 us there are, and 12 % came late in a self-test of 150 s. The interrupts run on core 0.
Done, faster: 36 frames a second instead of 26 (1200 x 620 clocks at 26.67 MHz). The shorter blanking is not Waveshare's; it lies within the limits of
another 1024x600 panel's datasheet (boards/, "notes"). Alone, the DMA channel takes 0.55 ms for a strip, beside a busy core 1 up to 2.3 ms, so a
timer on core 1 now holds it when a strip would come late. 40 frames ran clean too, but a page then took no presses for up to 0.52 s after a swipe.
60 is out of reach: it needs more than the 72 MB/s this PSRAM delivers.
Done, black or without touch: writes to the IO expander without a pause get lost (0 to 15 of 20 rounds in nine self-tests; none with 10 ms between them).
Writes now keep 10 ms apart, pin levels and PWM value are read back after switching on and every 5 s and written again if they differ, and the GT911
starts again when it stops answering. The dim screen is not explained: the expander held full brightness each time it was read.
Done: files are read in pieces of 512 bytes, a flash read holds back the panel's interrupt.
Done, if DMA ever fails for good: the CPU copies the frames (0.89 ms for a strip on average, 2.1 at most) and the pixel clock is halved, or core 0 would get
to nothing else.
Checked: simulator and C++ tests; all firmwares build; two independent reviews, findings fixed. Self-tests on the 7B: 10 minutes and, with the last
fixes, 2 minutes: 36 frames a second, no slips, no lost interrupts, no wrong picture rows, no DMA failures, no late strip while a page moves; presses are
taken at most 0.34 s after a swipe. DMA given up on purpose: 90 s without a restart, about 18 frames a second, some interrupts lost. Five chip resets
(before the last fixes): light and touch came up each time. Oleh saw the test screen: "Абсолютно все работает. Я вижу цвета."
Checked by Oleh: after moving the cable to the USB connector the screen came on by itself ("Да, переставил, работает"); with their pages on the deck,
asked whether the screen is all right and the firmware can be merged: "Да, вливай". They did not mention the four edges separately.
GitHub had no macOS runner for "Generated code + macOS app"; its steps ran on Oleh's Mac. All passed but one test, which has nothing to do with this
branch (same app code as `main`): `aDeckWithAnotherProtocolVersionIsUpdatedToo` fails in about half of its runs. Suspected: in `DeviceRegistry` an older
link that says Hello late replaces the newer one.
Left: why the screen was dim at first; the fix for the test above, in a branch of its own.

## 2026-12-22 — "Copy from another deck" takes the key actions along (branch `feat/copy-with-actions`)

Done: the copy also brings what the keys do and which application opens which page; both move to the new page when a page is split. Undo and redo
take pages and actions together. A page with a finer grid of its own keeps it where the keys stay at least 80 px; a page that is split takes swipes.
Checked: editor tests, type check, build; a dry run on Oleh's ES3C35P pages for the 7B: 12 pages, all 37 actions and 7 rules, no problems.
Merged at 73fe794 with GitHub's "Generated code + macOS app" still waiting for a runner; its steps passed on Oleh's Mac instead: `gen-proto.sh --check`,
builds of editor, virtual deck and plugin host, `swift build`, `swift test` (237 tests).
Copied to the 7B on 2026-12-22 with the editor's own functions while the app was closed (12 pages, 126 tiles, 37 actions, 7 rules); the deck confirmed it.
Left: the way through the editor's window: Oleh's first try did not work, and no editor window appears in the log.

## 2026-12-22 — Firmware updates from the Mac app (branch `feat/firmware-update`)

Done: steps 1 to 5 of [FIRMWARE-UPDATE.md](FIRMWARE-UPDATE.md). The deck takes a signed update over USB into its second slot, starts it on trial and goes back by
itself if display, touch, storage or links fail or the firmware hangs in its first 20 seconds. Settings > Decks and the menu bar panel
offer the update and say how it went. Scripts build and sign the files. New protocol messages, `PROTOCOL_VERSION` stays 1.
Checked: here, not on a deck: update logic with every reason to refuse and every failing step; the update screen in the simulator for all
boards; `swift test` with the virtual deck checking a real signature (good, goes back, wrong key); the signing script against the deck's own
code; all three firmwares build.
An independent review by a second agent approved the protocol change and found mistakes in the code, now fixed. The worst: with about every
second update the 20-second trial ended at once, so a bad firmware would have stayed. Also: a firmware on trial could delete a layout it
cannot read, the update screen could stay for good, and the app could report success after a cable pulled during the trial.
On the ES3C35P (2026-12-22, D-053 accepted by Oleh that day): its flash was copied, and the old firmware came back from the copy over USB.
An update to 0.0.2 took 42 s and was kept after its trial; 0.0.3, built to crash after 12 s, gave way to 0.0.2 by itself, and the app
code said so. The layout stayed. Oleh pulled the cable 19 s into an update to 0.0.4: the deck came back with 0.0.2 and its layout, and the same update then went through
(53 s). This ran the app's USB and update code without its window. The deck now runs the test build 0.0.4-dev, which takes updates
signed with this Mac's test key.
Oleh confirmed the screen ("на экране ок").
Left: 🔧 the button in the app's window on the deck; power lost during the 20-second trial; the other two boards. No release key exists, so normal builds take no updates.
Windows does not offer updates.

## 2026-12-22 — Plan for firmware updates from the app (branch `feat/firmware-update`)

Done: proposal D-053 with [FIRMWARE-UPDATE.md](FIRMWARE-UPDATE.md): source of the firmware, signature checked by the deck, what happens when cable or power go,
the way back.
Checked: against the repository and the ESP32 core in use: all boards have two slots, the core is built with rollback in the bootloader.
Left: approval, then the code. No code yet, nothing tried on a deck.

## 2026-12-22 — The app built from `main` runs with the deck and the lamp (branch `docs/main-build-confirmed`)

Done: `scripts/release-mac.sh 0.0.1`, signed for this Mac only, replaced the hand-made app in Oleh's `~/Applications`. Not published.
Checked: the script's own checks; deck (USB) and lamp connect, the plugin host runs on the bundled Node.js, a Claude hook without the key is refused (403).
Oleh confirmed the lamp on the deck with this build.
Left: a Claude Code request answered on the deck was not confirmed with this build. Not tried: long press, the timer to its end, the timer with
the Mac asleep, a second lamp. `listensLaterWhenThePortWasTakenAtFirst` failed once in CI on `main` and passed when repeated (12 of 12 runs here
passed); the cause is not known, perhaps another test took the freed port.

## 2026-12-22 — The phone as a deck without a board: goal written down (branch `docs/phone-as-deck`)

Done: D-090 and Phase 3b say what Oleh wants from it: everything the deck can do, lamps included. Two open questions are noted (the first, store app or web page,
was answered on 2026-12-27 by D-092).
The order does not change: the Mac comes first.
Checked: documents only.
Left: Oleh's answer about lamps while the computer is off.

## 2026-12-22 — Smart home confirmed on the real lamp (branch `docs/smart-home-confirmed`)

Done: Oleh tried the ten colour keys on the ES3C35P with the LSC ceiling light: "everything works great" (by voice, in Russian), white and yellow
included. With what was confirmed before, the smart home of pull/50 and pull/52 is checked on the device. A separate page for the
colours (pull/56) was tried out and dropped: Oleh keeps all ten on the lamp's page.
Checked: by Oleh on the device. That app was built before `main` with the security limits and the bundled Node.js was merged in; since then only
the tests have run.
Left: install the app from `main` (new bundle layout) and check the lamp with it. Not tried: long press, the timer to its end, the timer with the
Mac asleep, a second lamp.

## 2026-12-22 — Smart home in two levels: devices, and a page for each (branch `feat/smart-home-page`)

Done: "Smart home" is now a list of devices (name, on or off). A tap opens the device's page: brightness, on/off, timer, white tone, colours, back;
only what the device can do. Holding the tile switches it. "The lamp used last" is no longer used by the page. A new name in the Mac window reaches
the deck's tiles by itself; the page's own name goes with the next "Send to deck". "Add the page to the deck" pressed again adds devices connected
since. Both apps now tell plugins when a key is held and let go. No firmware or protocol change.
Checked: plugin host 94, editor 213, `swift test`, .NET 384; both pages in the simulator with Oleh's layout, landscape and portrait.
After Oleh's first try (2026-12-22): ready keys for white, warm white, yellow, orange, pink and turquoise beside the four colours, white first, all
in one view on a finer grid; the bar for the white tone looks and reads like the white it gives. The colour bar gave way.
The ten colour keys carry no words, as Oleh wants it.
Confirmed on the real lamp by Oleh (by voice, 2026-12-22): opening its page, brightness, colours, on/off, all off, and the timer's start, countdown and
end by hand.
Left: not tried are the long press, the timer running to its end, the timer with the Mac asleep, and a second lamp. The timer is the lamp's own countdown (data point 26); Oleh's lamp reports it, running it
is not tried yet. No schedules by time of day. Swiping past the last or first page also reaches the device pages.

## 2026-12-22 — Smart home page for lamps of any brand (branch `feat/smart-home-page`)

Done: one kind of lamp tile, whatever the lamp is connected through; Tuya, Matter and Home Assistant are sources behind it. Matter lamps
got white tone and colour. The editor has its own "Smart home" window: my devices, "What do you have?" with what each way needs, and "Add the
page to the deck", which adds the lamps' page and, where there is room, a tile on the main page that opens it and shows how many lamps
are on. "Smart home" is also in the menu bar panel and in Settings → Plugins. White and colour tiles on the page act on the lamp used last. Tiles made for Tuya lamps before keep working.
From the security audit: only an entity id gets into a Home Assistant request (`ha_toggle`, `ha_scene`), and false Tuya announcements can no
longer fill the list, cause Keychain writes or cut off a connected lamp.
Checked: plugin host tests (simulated Tuya lamps, Matter devices and Home Assistant), editor tests, translations, and the page in the simulator
for the ES3C35P in both orientations.
Fixed: the menu bar panel closed the key window, which could be the editor instead of the panel.
After the first real lamp (2026-12-22): a dial shows its level as a bar that follows the finger, 5 percent a step over the tile's width (before: 22 px a
step and a 4 px line), and a short drag no longer counts as a tap. One lamp gets a tile two places wide. "Add the page to the deck" says what it
did and that "Send to deck" comes next, and adds the page only once. Firmware changed for the bar; the protocol did not.
Left: brightness, on/off and all off on the real lamp, and the new bar on the ES3C35P. No Matter device or Home Assistant tried. The deck cannot outline the chosen lamp as in the sketch; the white and
colour tiles show its name instead. On a full main page the tile has to be placed by hand.

## 2026-12-22 — Tuya and LSC lamps from the deck (branch `feat/smart-lamps`)

Done: lamps on the local network with protocol 3.3, 3.4 and 3.5, version and address found by themselves. On/off, brightness, white tone, colour, all
lamps off; keys and dials; tiles follow the lamp, also when the phone app changes it. A lamp wizard in the editor (Plugins →
Smart Home) finds lamps and gets their keys from Tuya once (D-067), instead of JSON by hand. A tile picks its lamp from a list, and a dial
can run a plugin action. New pack "Smart home" (packs can now carry actions). Details: docs/PLUGINS.md, "Tuya lamps".
Checked: plugin host 82 tests (31 new) and its build; editor 210, check and build; `swift test` 222; 912
i18n keys. tinytuya's own client talks to the simulated lamps in all three versions. Wizard and pack looked at in a browser.
Left: no real lamp, no real request to Tuya yet: not to be merged before Oleh saw it work. The app bundle needs
`NSLocalNetworkUsageDescription`. "All lamps off" covers Tuya lamps only, not Matter or Home Assistant.

## 2026-12-22 — Security audit before the first Mac release (branch `chore/security-audit`)

Done: all 40 items of the checklist, in [SECURITY-AUDIT.md](SECURITY-AUDIT.md). The local plugin server now refuses web pages and
limits connections that have not registered (8, for 5 s, 256 KB). The mail plugin refuses line breaks in account data, stops
reading after 1 MB, and opens only installed applications by name. Test values gitleaks finds are in `.gitleaksignore`. README
says what leaves the computer.
Checked: Mac 227 tests (the web page test fails without the fix), plugin host 57 tests with a real TLS mail server, gitleaks over
the whole history, `npm audit` and trivy: 0.
Left: two low findings in the smart-home plugin, reported to `feat/smart-lamps`. Windows needs its own pass. The deck's flash is not
encrypted. Firmware updates must check a signature from the first one on.

## 2026-12-22 — One command for the Mac release (branch `feat/mac-release-build`)

Done: `scripts/release-mac.sh 1.0.0` builds the editor, the plugins and the app and makes `DeckPult-1.0.0-mac-arm64.dmg`. The app
brings its own Node.js 24 LTS (D-049): pinned, checked against its hash and signature, signed again with only the right to compile
JavaScript. Developer ID signing and notarization run when two variables are set; without them the script says UNSIGNED. The app
has permission texts in three languages, also for the local network and Automation, which had none. "Check for Updates" offers a release
only if it has a file for this Mac. Licences of all parts are inside. CI builds the image with Xcode 27 and starts the app. The
script refuses Xcode 26: its first CI run showed that such an app looks for its texts in the folder it was built in.
Checked: the image on this Mac without credentials: 29 MB, 126 MB installed; all parts found; the built plugin host passes its 4 tests
with the bundled Node under the hardened runtime (Matter included). The signing steps ran with stand-ins for Apple's tools:
accepted, refused, no profile, no identity. Update check: tests, and GitHub's real answer (404: no release yet). Mac 224 tests.
Left: never signed or notarized for real. The released app was started by CI only, not next to a deck. No app icon.

## 2026-12-22 — "Muted" in the app's language, a reliable virtual deck test (branch `fix/muted-and-deck-test`)

Done: the Mac app shows `shell.tile.muted` on the volume tile and the volume dial, like Windows; the text is built in one
place. The unstable test ("activates a complete upload on commit") looked at what the host had received while the deck's
last message was still on its way: the deck changes its state first and sends (encrypted, so later) afterwards. The test
now asks the deck with a Ping and waits for the answer. Slowing the deck down also showed a real fault in the mock host: it
dropped messages that had arrived before the connection closed but were not decrypted yet, so the last press of a script
could get lost.
Checked: with every message of the deck delayed by 40 ms the old test failed each time and "runs a script … --key-file" in 3
of 8 runs; after the fix 10 full runs and 25 runs of the latter passed. Virtual deck 135, Mac 222 tests, i18n check.
Left: nothing. Other red CI runs of 2026-12-21/22 were GitHub not providing a macOS machine, not tests.

## 2026-12-22 — Tuya keys without a developer account: research (branch `docs/tuya-key-research`)

Done: docs/TUYA-KEYS.md. A QR login with Smart Life gives the keys without a developer account, but the known programs use Home Assistant's client id.
Recommendation: ask Tuya for an id of our own, build it only then.
Checked: read source code, documentation, terms and user reports; no account used, nothing built.
Left: Tuya's terms do not settle the use of another project's id. Whether the LSC app can scan the code was not tested by anyone found.

## 2026-12-22 — Screen off and wake from the Windows tray (branch `feat/windows-screen-power`)

Done: each deck in the tray menu has Screen → Off and Wake (`ScreenPower`, D-029). No new texts, no protocol change.
Checked: `DeckPult.Tests` 384 (2 new) on the Mac. The menu itself is built by CI only.
Left: never ran on the RedmiBook. Later, only when Oleh asks for more on Windows: the weather panel, `system-media`, risk
test R1.

## 2026-12-22 — Plugins on Windows (branch `feat/windows-plugin-host`)

Done: the Windows app starts the plugin host and serves it as docs/PLUGINS.md says: token, tiles, keys, dials, settings,
`request` (Approve and Deny in the tray menu) and `holdPage`. Settings are one file encrypted with DPAPI; fields starting with
`_` never reach the editor. The editor's Claude Code snippet has a Windows form that works in Git Bash and in PowerShell. The
host is bundled like the editor. No protocol change.
Checked: `DeckPult.Tests` 382 (11 new, one with the built plugin host and a Claude Code hook) on the Mac; editor 204 and plugin
host 52 tests; the Windows snippet runs only in CI's Windows job.
Left: never ran on the RedmiBook. `system-media` does nothing useful on Windows (its volume tile would show a wrong value). A
long request detail is wrapped in the tray menu, not scrolled. Node.js is not bundled.

## 2026-12-22 — Side strips on Windows (branch `feat/windows-side-strips`)

Done: the Windows app sends volume, mute and music state for the strips beside the grid (D-051), takes their volume, mute
and lock keys, and corrects the deck when a turn had no effect. Players are the ones Windows itself lists. The music keys
stay with the deck (HID): Windows gives media keys to browsers too, unlike macOS.
Checked: `DeckPult.Tests` 371 (3 new) and `DeckPult.Windows.Tests` 4 on the Mac (the latter do nothing there).
Left: never ran on the RedmiBook. A change made on the computer reaches the deck up to a second later. The weather panel
(D-052) is not sent by the Windows app.

## 2026-12-22 — Live widgets and the volume dial on Windows (branch `feat/windows-live-widgets`)

Done: the Windows app fills the clock, CPU, memory, volume and command widgets and answers the volume dial, as the Mac app
does. "Muted" on the tile is in the app's language (new key `shell.tile.muted`). Command output is read as UTF-8 or in the
console's code page, for at most 10 s and 64 KB. New test project `DeckPult.Windows.Tests`: CI runs the Windows-only code
on a real Windows for the first time.
Checked: `dotnet test` of `DeckPult.Tests` 368 (9 new) and `DeckPult.Windows.Tests` 3 on the Mac (the latter do nothing
there); i18n check. The whole solution with the WPF app is built and tested by CI only: this Mac has Homebrew's SDK.
Left: never ran on the RedmiBook. The Mac app still has "Muted" in English in its code.

## 2026-12-22 — The deck asks when Claude Code asks (branch `feat/claude-permission-requests`)

Done: the `claude-code` plugin and the editor's snippet use Claude Code's `PermissionRequest` hook instead of PreToolUse
(D-069, approved by Oleh). Reads and other calls that need no permission no longer reach the deck. The question is open in
Claude and on the deck at once, the first answer counts; no answer, a timeout or closing DeckPult denies nothing. New hooks
PostToolUse, UserPromptSubmit and SessionEnd take a request answered in Claude off the deck and feed the status tile.
While a request waits the deck opens the page with its Confirm tile and then goes back (new plugin message `holdPage`; no
protocol change). Found on Oleh's deck: three requests arrived while another page was open, and nobody saw them. Confirm is
now ignored for the first second instead of 400 ms, because the page can open under a finger.
Snippets copied before this change go to an address that no longer exists: Claude then asks as usual.
Checked: plugin host typecheck and 52 tests; editor check and 203 tests; `swift test` 222 with the built host; i18n 842 keys.
Live with Claude Code 2.1.337 and the editor's snippet in a scratch project, simulated deck keys: Confirm ran the command,
Cancel denied it, Stop ended the turn, an answer in Claude cleared the deck; a Read did not ask.
On Oleh's ES3C35P with live Claude Code (2026-12-22): the page opened by itself, Approve ran the command, Deny refused it, Stop ended
the turn.
Left: the hooks are only in a scratch project, not in Oleh's own Claude settings; the deck does not report swipes, so it can return to an older page; a "no" given in Claude can leave the request on the deck for up to 2 minutes.

## 2026-12-21 — Drop the page preview from the menu bar panel (branch `fix/menu-drop-preview`)

Done: the panel no longer draws a picture of the deck's page. Pages that let the deck pick the grid (no cols/rows)
were drawn as 3 × 2, so on a 4 × 3 deck the tiles spilled over the whole panel; Oleh asked to remove it. "Show page"
stays. Screen Off / Wake confirmed by Oleh on the ES3C35P from the panel and the deck (D-029).
Checked: `swift test --package-path app-macos` 221; the panel captured with Oleh's layout on the virtual deck.
Left: nothing.

## 2026-12-21 — Turn the deck's screen off from the Mac (branch `feat/screen-off-now`)

Done: new host → deck message `ScreenPower { on }` (proposed decision D-029, no version bump: older firmware answers
"unexpected message"). Off runs the same code as the deck's own "screen off" key, on wakes it; nothing is stored.
Regenerated nanopb, Swift and C# code, two new fixtures, the virtual deck accepts it. The Mac app sends it from the
menu bar panel (Screen: Off / Wake) and Settings → Decks (Turn Screen Off Now / Wake).
Checked: `scripts/gen-proto.sh`, virtual deck `gen:check`, typecheck and 135 tests (1 new); simulator build and 122
C++ tests (dispatch test sends both fixtures); `swift test` 221 (1 new); i18n 845 keys; firmware for all three boards
(see the pull request); the panel captured with the virtual deck.
Left: not pressed on a board yet; the Windows app does not send it.

## 2026-12-21 — Updates in the Mac app's settings (branch `feat/mac-design-rest`)

Done: Settings → General has an Updates group: the app's version, each known deck's firmware version (from its
`Hello`), and "Check for Updates", which asks GitHub's API for the newest release only when pressed and links to its
page (built by the app from a checked tag, never taken from the answer). The repository has no release yet, so today it
says so. "New decks" from design A is left out: following the app in front is already on for every new deck, and when a
key fires is still Oleh's open decision (firmware).
Checked: `swift test --package-path app-macos` 220 (2 new), i18n 841 keys; the group captured with the virtual deck
(firmware 0.0.0-virtual); GitHub answers 404 for the latest release today.
Left: firmware is not updated from the app; there is no release pipeline yet.

## 2026-12-21 — Merge the whole stack into main (branch `feat/mac-language-icon`)

Done: on Oleh's word ("вливай всё") every open pull request from pull/3 to pull/40 goes into `main`, top down. The three
pieces the top branch lacked were merged into it first: the ES3C35P check (pull/16, its boot log line kept in the newer
form), the review record on `feat/phase-5-plugins`, and `main`'s own merge commits. The hardware gates of pull/3–5
(7B and ESP32-2424S012) are not passed: merged by Oleh's decision, the check stays in Needs Oleh.
Checked: `check-boards.py`, `check-i18n.py`; the merge changes only board notes and STATUS against the tested top branch.
Left: the two boards above.

## 2026-12-21 — Language and menu bar icon in the Mac app's settings (branch `feat/mac-language-icon`)

Done: Settings → General now chooses the language (Same as macOS, or each catalog language in its own name), with
"Restart Now" when it differs from the running one, and what the menu bar icon shows: "Deck and Claude Code" (filled
while a deck is connected, orange dot for a request; the default), "Deck only" (no dot) or "Hidden" (back only while a
request waits). Opening DeckPult while it runs now opens its Settings (a distributed notification naming the data
folder, so a developer copy and the installed app stay apart): the way back with the icon hidden. Both choices live in
`<data folder>/app-settings.json`; a broken file gives the defaults. The old text that sent people to macOS's Language &
Region is gone (DeckPult is not listed there: its texts are not Apple localizations).
Checked: `swift test --package-path app-macos` 218 (2 new), i18n 832 keys. Live with a test copy and the virtual deck:
Ukrainian from the file, hidden icon absent from the menu bar, a second launch opened "Налаштування DeckPult", and a
Claude Code request brought the hidden icon back (filled, with the dot) until it ended.
Left: "Restart Now" was not pressed by hand.

## 2026-12-21 — Claude Code request card in the menu bar panel (branch `feat/mac-claude-card`)

Done: a plugin can now show what it waits on the user for: new plugin → app message `request` and app → plugin
`answerRequest` (docs/PLUGINS.md). The Claude Code plugin sends its waiting tool request (project, tool, the command or
file, place in the queue, time left); the menu bar panel shows it as a card with Deny and Approve, and the menu bar icon
gets an orange dot while it waits. An answer names the request, so a late click cannot answer the one behind it. The card
goes when the request is answered (by a key or the panel), times out, or its hook or the plugin host goes away. Strings in
en, de and uk.
Checked: plugin-host typecheck and 49 tests (1 new); `swift test --package-path app-macos` 216 (1 new, and the built-host
test now denies a real hook request from the panel); editor check; i18n 826 keys. Live: test copy with the virtual deck on
a pty and real hook requests over HTTP: the card showed both requests (1 of 2, timer, wrapped command), cleared itself
when the caller gave up, and the orange dot appeared in the menu bar.
Left: Approve and Deny were not clicked by hand (answered through the hub in tests); like the deck, the card asks only
while a Confirm tile is on a connected deck.

## 2026-12-21 — Settings window and menu bar panel in the Mac app (branch `feat/mac-settings-menu`)

Done: the design Oleh chose (settings from direction A, menu from direction B). The Settings window (⌘,) has a sidebar:
General (open at login, language as macOS picks it, version, data folder), Decks (name, status, brightness, screen off
after, layout and Wi-Fi), Pages by app (the follow switch and the rules, which can be turned off or removed), Plugins
(what runs; set-up stays in the editor), Weather (moved here from its own window), Approved commands (the commands keys
run, each can be revoked; hashes no key names any more are only counted) and Permissions (Accessibility and Bluetooth
state, links to System Settings). The menu bar icon now opens a panel: the deck with a drawing of its page, its links,
"Show page", brightness, "Follow the app in front", and Edit Layout, Weather, Settings and Quit. Brightness and
screen-off time go to the deck as `SettingsUpdate`, which no host sent before; the Mac keeps them in
`deck-settings.json` and sends them again when the deck connects (a deck never set from this Mac keeps its own). Strings
in en, de and uk.
Checked: `swift test --package-path app-macos` (215 tests, 3 new for deck settings), `python3 scripts/check-i18n.py`
(822 keys). Every Settings section and the panel were run against the virtual deck on a pty and captured.
Left: the Claude Code request card from design B needs a new plugin → app message; "Screen off now" needs a protocol
message; the deck does not report its page, so the panel shows the page last chosen there. Not yet tried on a board.

## 2026-12-21 — System and window plugins in the running Mac app (branch `fix/mac-plugins-others`)

Done: tried system-media, window-management and gemini with the running app and a virtual deck. Found and fixed:
- Next and Previous did nothing, and Now playing always showed Stopped, on a Mac without Spotify: one AppleScript named both
  Spotify and Music, and Spotify's words do not compile where it is not installed. Now each running player gets its own script.
- CPU showed the load average per core (92 % while `top` said 62 %): now the busy share between two readings, matching `top`.
- RAM showed 99 %: Node's `freemem()` on macOS leaves out cached memory. Now from `vm_stat` as Activity Monitor counts it (77 %).
- Window moves used the whole desktop from Finder with a fixed 25-point menu bar, so on Oleh's Mac (Dock on the left, 30-point
  menu bar) a left half went under the Dock. Now the visible frame of the window's own screen; next display uses the same.
Checked: plugin-host typecheck and 48 tests (readings from a real `vm_stat`, the scripts compile with `osacompile`, the screens script
runs); live tiles against `top`, `vm_stat` and the volume settings; the computed left half on this Mac (x 67, y 30, 1246 × 1050).
Pressed on Oleh's yes, through the plugin code on this Mac (not through the app: a bare build has no Accessibility), state
restored afterwards: all six layouts placed the window exactly (left edge 67 beside the Dock, right edge 2560, top 30); next
display does nothing with one screen; minimize all hid the other apps, cycle windows with one window kept it. Volume: the key
mutes and unmutes, the encoder moves in 5 % steps, the tile matched macOS each time. Playback: the plugin finds Music, Now
playing showed the playing track; play/pause, next and previous reach Music, but on this Mac Music stops for good after any of
them, exactly as with the same command typed into `osascript` (the library holds purchased tracks in the cloud).
Left: the Gemini tile shows Ready
because nothing writes `~/.gemini/deckpult-status.json`; Gemini CLI does not. Browsers are not asked for Now playing.

## 2026-12-21 — Claude Code plugin in the running Mac app (branch `fix/mac-plugins-live`)

Done: tried the plugins in the running app: the built macOS app (own data folder) with the built plugin host, a virtual
ES3C35P on a pseudo terminal with a Claude page (status, Confirm, Cancel, Stop), and real `claude -p` sessions with the
editor's hooks. Confirm let the command run, Cancel denied it, Stop ended the turn; the tile showed Idle, the request,
Working… and Stopped. Found and fixed: two copies of DeckPult (a developer build next to the installed app) wrote their
hook secret into the same `~/.deckpult/claude-hook.header`, so the second one silently broke the first one's hooks. Now a
port other than 47832 has `claude-hook-<port>.header`, and the editor's hooks name the file for their port; the default
port keeps the old name, so existing hooks still work. The editor also takes the port by the plugin's rule (an invalid
value means 47832, as in the plugin). A built-host test failed whenever a DeckPult was running (default port taken); it
uses a free port now.
Checked: plugin-host typecheck and 40 tests (two copies keep their secrets apart, the editor's command finds the file);
all macOS tests (203, with the built host); editor check, 202 tests and build; i18n (756 keys). Live check repeated on
the fixed build.
Left: not tried on the real board; the other plugins (mail, smart home, media, windows) still only in tests. Every
rebuild of a `swift run` build makes macOS ask for its Keychain item again (known, app-macos README). The status tile
shows Working… only after the first tool request, since the editor's hooks are PreToolUse and Stop only.

## 2026-12-20 — Panels: weather above, all pages below (branch `feat/swipe-panels`)

Done: a swipe down opens the weather (now, the next five hours, tomorrow), a swipe up an overview of all pages; a tap there
opens the page. A page's own up/down swipe wins (D-052, proposed). The Mac app has a new menu item "Weather…" to search for a
city and gets the forecast from Open-Meteo every 30 minutes. New reserved page id `@weather`; `deckpult.proto` is unchanged.
On the ES3C35P on 2026-12-20 (Oleh): swipes look clean, but pulled back in one drag the finger slid through the page into the
opposite panel. Fixed: a vertical drag now stops at the page. The simulator has `--presenter`, which runs the board's swipe code.
Checked: 122 simulator tests (the panels on the ES3C35P and the ESP32-2424S012), screenshots on three screens with the real
nine-page layout, firmware for all three boards, all Swift tests, 132 virtual deck tests.
On 2026-12-21 Oleh confirmed the fixed version: "на экране ок". The weather city is set in the Mac app.
Left: before this firmware the board froze during a reset for flashing, and Oleh once saw
the picture fall apart while swiping; neither came back, cause unknown (the panel bus runs at 80 MHz, above the datasheet's
62.5). Without PSRAM (ESP32-2424S012) long page names are cut on the overview. The Windows app has
no weather yet. The editor does not mention the panels when up/down is not configured.

## 2026-12-20 — Music keys for a browser go through the Mac app (branch `feat/side-media-host`)

Done: play/pause on a muted YouTube video opened the Music app, because Safari is no player for macOS then. While a browser
plays, the deck now sends play/pause and next to the host (`toggle_state` of the `media` update). The Mac app passes them to
the player macOS knows, or else presses YouTube's own button in a Safari window. It never opens Music.
Checked: 117 simulator tests, firmware for all three boards, all Swift tests, 131 virtual deck tests. A page with a test
tone was paused this way, and the app's search finds YouTube's play button in Safari.
On the ES3C35P on 2026-12-21 (Oleh): a muted YouTube video in Safari pauses from the deck.
Left: YouTube offers no "next" button for some videos; then the key does nothing. A muted video
in Chrome cannot be paused. Finding the player uses a private macOS framework through `osascript`.

## 2026-12-20 — Side strips beside the grid (branch `feat/side-strips`)

Done: the free room beside a grid now holds controls that are the same on every page (D-051). Left: volume slider and mute.
Right: home and lock, or play/pause and next while Music, Spotify or a browser plays (and 5 minutes after a pause), and screen off.
Swipes still turn pages, also when they start on a strip; only up and down on the slider changes the volume. The messages
use the reserved page id `@side`, the protocol itself is unchanged. The Mac app follows volume, mute, output device and the
players' own announcements, so it asks for no new permission.
Checked: 117 of 117 simulator tests (new: core test and a script for the strips), firmware builds for all three boards, all
Swift tests, 130 virtual deck tests, i18n and board checks.
On the ES3C35P on 2026-12-20: home, lock and screen off work (Oleh). The slider changed the Mac's volume (macOS log), but in
silence nobody could tell, so the deck now shows the level in percent and the Mac plays its volume sound after a turn.
With that, Oleh confirmed the volume too.
Oleh also confirmed that play/pause stops YouTube in Safari.
Left: "next" is not confirmed on the board. Safari does not offer a muted video to macOS as a player, but the deck shows
the music keys for it; play/pause then opens the Music app. YouTube and other sound from a
browser counts as music too (Safari's engine and Chrome tried with a test tone), but macOS shows its pause only about 10 s
late. The lock uses a private macOS call. Windows does not send volume or music yet, so there only home and screen off show.

## 2026-12-20 — One tap fires once (branch `fix/touch-double-press`)

Done: on the ES3C35P many taps fired twice. The Mac app's log shows presses 13 to 107 ms apart (10 of 57), faster than a
finger: the touch controller reports "no touch" for a moment and the firmware took each such reading as a lifted finger.
`deck_touch_filter` (`hw_logic.c`) now counts a finger that has not moved as lifted only after 60 ms without a touch. A
moving finger is still released at once, so swipes keep their speed. All boards use it.
Checked: new unit test (lost readings, slow lift, real double tap, swipe, second finger, clock wrap); 116 of 116 simulator tests;
the firmware builds for all three boards.
On the ES3C35P: flashed on 2026-12-20, Oleh confirmed that everything works.
Left: not tried on the 7B and the ESP32-2424S012. A tap acts up to 60 ms later than before. If doubles return, the hold is too short.

## 2026-12-19 — Keep the macOS tests from stalling each other (branch `fix/mac-test-stalls`)

Cause: the virtual-deck test compiled the deck on the main actor and waited there. On a slow CI runner that took 3 to 8 s, in which no other
main-actor test could go on, so tests with a 5 s wait failed at random. The Wi-Fi limit test also raced the 0.5 s authentication limit.
Done: the build no longer blocks the main actor. The Wi-Fi test is two tests, one for the number of connections and one for the time limit;
all other Wi-Fi tests use a long limit. An entry that had landed inside this file's header is back in the log.
Checked: with the build slowed by 7 s the old tests failed in 2 of 2 runs, the new ones passed in every run. Breaking either Wi-Fi limit
in the app's code makes its test fail.
Left: other tests still use short real-time pauses; none of them failed in the CI logs looked at.

## 2026-12-19 — Host actions in the Windows app (branch `feat/windows-host-actions`)

Done: the Windows app now carries out what keys do on the computer: open an application or link, run an approved command, several
steps, switch the page, and follow the application in front (`WindowsActions`, `ForegroundAppWatcher`, Start-menu application list).
As on the Mac, an application outside the usual folders opens only after approval (`apps.approval`, `apps.approve`, `apps.revoke`), with
the same hash. Actions and approvals are kept in the local, not the roaming, data folder. A failing step of a toggle or an encoder
command is an answer now, not an unobserved exception.
Checked: 354 Windows tests on the Mac (9 new: locator, Start-menu list, approval, cmd line, process time limit and cancel, bridge);
`DeckPult.Windows` builds on the Mac. The WPF app was not built here (only CI can) and nothing ran on Windows.
Left: live widgets, the volume encoder and the plugin host on Windows; store apps without a Start-menu shortcut are not listed; windows
of elevated programs do not switch pages. No test asserts the Mac's and Windows' application hash against one shared vector.

## 2026-12-19 — Stop the macOS tests from failing at random in CI (branch `fix/phase-5-plugins-run`)

Done: the test changes of `fix/mac-test-stalls` (pull/29) taken over here. The virtual-deck test built the deck on the main actor and held
up all other tests there, 6 s in the failed run of pull/27. No app code changed.
Checked: with a build 7 s slower the old tests fail on the Mac and the new ones pass; all 204 macOS tests pass.
Left: the run in CI.

## 2026-12-19 — Join plugin texts and Matter (branch `fix/phase-5-plugins-run`)

Done: `fix/plugin-i18n` and `feat/phase-5-matter` (entries below) merged here. The Matter texts now come from the catalogs like all others
and follow the app's language. The hook test "refuses a body over the limit" no longer fails now and then: it sent a body the server had
already refused.
Checked: plugin-host typecheck and 38 tests, the hook tests 40 more times in a row; all macOS tests (203) with the built host; editor check,
199 tests and build; i18n (729 keys); board profiles; 130 virtual-deck and 348 Windows tests (on the Mac).
Left: not tried in the running app, on a deck or with a real Matter device. CI has not run on the joined branch. Shell widgets still cut
text by characters, so long Cyrillic text may not fit (`ActionEngine.swift`).

## 2026-12-19 — Matter controller in the smart-home plugin (branch `feat/phase-5-matter`)

Oleh chose matter.js inside DeckPult over going through Home Assistant (D-066 named it already).
Done:
- Devices already on the network are added with their pairing code in the Smart Home settings, listed there and removed there. The action
  `matter_toggle` is back: on/off, dimming with an encoder, and tiles follow changes made at the device.
- The fabric's keys are in the private setting `_matter` (Keychain). Fields starting with `_` no longer reach the editor, and saving settings
  now changes only the given fields; before, an open Plugins dialog would have written old values over newer ones.
- matter.js 0.18.2 (Apache-2.0) is bundled into one file of 2.6 MB (0.7 MB compressed) at build time and loaded only when Matter is used; the built host still needs
  no `node_modules`. New dev dependencies: `@matter/main`, `@matter/nodejs` (Apache-2.0), `esbuild` (MIT). Node 22.13 is the minimum now.
- The plugin host lets its plugins finish before it closes the connection, so their last settings are saved.
Checked: plugin-host typecheck and 31 tests, among them simulated Matter devices (real pairing and encryption, network in memory) switched
from a tile, and the built host started from a folder without `node_modules`; all macOS tests (203); editor check, 198 tests and build;
i18n (611 keys); board profiles; 130 virtual-deck tests. Firmware, simulator and Windows were not touched and not run.
Left: no real Matter device, network or sharing from Apple or Google Home was tried. No Bluetooth pairing; the maker's certificate is not
checked against the CSA's list (needs the internet). The new texts are in all three
catalogs under the keys of `fix/plugin-i18n`, but show in English until that branch is merged in: then `t` in `plugins/smart-home/matter.ts` gives
way to keys in the manifest and `ctx.t`. The German and Ukrainian texts need a reader. Windows runs no plugins yet.

## 2026-12-19 — Plugin texts in English, German and Ukrainian (branch `fix/plugin-i18n`)

Done:
- The plugins hold no text for the user any more. Manifests name keys (`plugin.…`) of `i18n/*.json`, 125 new ones; the editor shows them in
  its language, and the plain text of a third-party plugin as it is. Rules and key names: `docs/PLUGINS.md`, "Texts and languages".
- The macOS app tells the plugins its language in `registered`; tiles and the answers to Claude Code follow it (`ctx.t`).
- Plugin tile texts are cut to the deck's limit in bytes, not characters: a longer Ukrainian text would not have fitted its field.
Checked: plugin-host typecheck and 28 tests (every manifest text has a key in all three languages, no unused key, tile texts fit; the built
host in German); all macOS tests (201), with the built host in Ukrainian; editor check, 198 tests and build; i18n (715 keys). The Plugins
dialog looked at in a browser in Ukrainian and German.
Left: not tried in the running app or on a deck; the German and Ukrainian texts need a reader. CI has not run. Shell widgets still cut by
characters (`ActionEngine.swift`). The plugin-host test "refuses a body over the limit" fails now and then with `write EPIPE`, also
without this change (1 of 30 runs).

## 2026-12-18 — Make the Phase 5 plugins run on macOS and close security gaps (branch `fix/phase-5-plugins-run`)

Cause: `plugins/` had no `package.json`, so the plugins were built as
CommonJS and the host stopped with a missing export. The old tests ran the sources, not the build. Matter was a stand-in without a device behind it.

Done:
- The built host starts. Its output goes to the system log; an early exit is logged, shown in the editor and followed by up to three restarts.
  The host ends with the app, and a second copy of the app on the same data folder ends at once.
- Claude Code hooks: secret per start in a 0600 file, Origin and Host checks, 1 MiB limit, a queue for several sessions, current answer format,
  a port that cannot be used is shown. Without a Confirm tile on a connected deck Claude asks as usual. **Hooks copied earlier must be copied again.**
- Plugin settings are in the Keychain; old plain files are moved there and deleted. A connection gets only its own plugins' settings and events.
  Tuya local keys moved from tile parameters into the settings. The stand-in for Matter is gone, so no Matter action is offered.
- Widget commands: output is read while they run, 64 KB kept, ended after 10 s; widgets no longer wait for each other.
- Opening an application outside the usual folders needs approval on this computer. Preset files carry no host actions today, so an imported
  preset could not reach this yet. Approval of shell commands is unchanged.
- CI: new plugin-host job; the macOS job builds the host, otherwise its end-to-end test is skipped. Dev dependencies `ws`, `@types/ws` (MIT).
Checked: plugin-host typecheck and 22 tests, among them the built host as its own process and the copied `curl` command; all macOS tests (201),
among them a key press from a simulated deck through the real hub into the built plugin host; editor check, 197 tests and build; i18n
(590 keys); board profiles; 130 virtual-deck, 116 simulator and 348 Windows tests (on the Mac). By hand: Keychain store with a test service, second copy of the app, CPU/RAM/volume widgets.
Left: not tried: the whole app with plugins, a live Claude Code session, real mail, Home Assistant, Tuya, window moves, playback, a real deck.
CI has not run. The app does not send `keyUp`/`keyLong` to plugins. Node must be
installed. Plugin setting labels are still hard-coded English. Nothing writes the file the Gemini widget reads.

## 2026-12-18 — Smooth swipes and a review of the Phase 3 to 5 work (branch `fix/smooth-swipes`)

Done: page swipes and transitions on the ES3C35P no longer go through LVGL. Pictures of the pages a swipe can reach are prepared while
nobody touches the screen; a task on the other core moves them, one frame per panel refresh. The settle starts with the finger's speed.
The page switch waits until the animation is over. Panel bus 80 MHz (the 60 MHz in the profile really ran at 40). Also fixed: a
neighbour page showed old live values while swiping. New env `es3c35p-perf` measures swipes with synthetic touches and sends no keys.
LVGL's widgets now live in PSRAM on the S3 boards: 55 KB of internal RAM stay free instead of 12 KB. An earlier state of this branch
left too little for Bluetooth ("BLE_INIT: Malloc failed" when the Mac connected).
Checked: on the ES3C35P, turned by 90 degrees, 2 pages: 16 to 17 ms per frame (before: 69 to 146), longest gap in the last run 29 ms
(before: 211), first frame 14 to 29 ms after the swipe is recognised (before: about 80). 116 simulator tests, all three boards build,
board and i18n checks. Oleh saw no coloured artefacts on an intermediate build.
Left: Bluetooth with the final firmware has not been seen connecting: after the flashes the Mac stays "not connected" although both sides
still have the bond; the firmware from before this branch behaved the same when put back. The final firmware has not been confirmed by finger; other rotations, zoom and fade were not seen on the board; the 7B and the
ESP32-2424S012 still use the old animation path. Some flicks have one 26 to 29 ms frame, cause unknown.

Review of `8bc77d0` to `d4b3b8c`, open findings:
- Plugins do not run at all: the built plugin host stops at start ("does not provide an export named 'createClaudeCodePlugin'"), and
  the Mac app does not report it. The entry below that calls Phase 5 complete is wrong in this point.
- Windows: no code executes host actions; the plugin list is always empty. The Matter adapter is an in-memory fake, and nothing writes
  the file the Gemini widget reads.
- Security, from reading the code: the Claude Code hook server on 127.0.0.1:47832 takes requests from any local process or web page;
  mail and smart-home passwords are stored in plain files and sent to every plugin; an imported preset can open any app unasked.
- A shell widget that prints more than 64 KB or never ends blocks all widgets. Two copies of the Mac app can run at once.
- Shell commands themselves are properly gated: no way around the approval was found.

## 2026-12-18 — Push Phase 3 polish, Phase 4 and Phase 5 for review (branch `feat/phase-5-plugins`)

Done: the polish commit moved off `feat/orientation` to `feat/phase-3-polish`; three stacked PRs opened: pull/23 (polish), pull/24
(Phase 4), pull/25 (Phase 5).
Checked: on each of the three commits: gen-proto --check, i18n, boards, virtual deck, editor, simulator (115 tests), firmware for all
three boards, macOS and Windows tests (348): all green. Read for secrets, Russian text and new dependencies: none found.
Left: no line-by-line review. Open points are in the PRs: light theme removed; shell approval is a button in the editor web view;
plugin passwords and tokens are plain JSON; plugin setting labels are hard-coded English; nothing confirmed on a board.

## 2026-12-18 — Phase 5: Plugin host & 6 first-party plugins (branch `feat/phase-5-plugins`)

Done:
- Defined the local loopback WebSocket plugin protocol in `docs/PLUGINS.md` (zero changes to `proto/deckpult.proto`, strict `127.0.0.1` binding with random per-session token, local-only settings/credentials per `D-030`/`D-060`).
- Implemented `@deckpult/plugin-host` (`plugin-host/`, zero runtime npm dependencies, Node >= 22.12) with per-plugin fault isolation and automatic reconnect.
- Implemented all 6 first-party plugins in `plugins/`:
  - `claude-code` (`D-062`): loopback HTTP hook server (`127.0.0.1:47832`) for `PreToolUse` Confirm/Cancel/Stop + AI Hub Bar limits reader.
  - `gemini` (`D-063`): CLI status/limits widget + Quick AI Prompt launcher.
  - `system-media`: CPU, RAM, Volume dial/meter, Now Playing + playback controls.
  - `window-management` (`D-065`): halves, thirds, maximize, next display, minimize all, cycle windows (macOS & Windows).
  - `mail` (`D-064`): zero-dep read-only IMAP4rev1 over `node:tls`, multi-account unread counts + last From/Subject.
  - `smart-home` (`D-066`, `D-067`): Home Assistant REST toggle/dimmer/scene, Tuya Local LAN v3.3 (AES-128-ECB + CRC32 over TCP 6668, strictly local-only), Matter adapter.
- Integrated `PluginHub` (loopback RFC 6455 WebSocket server on `NWListener`) + `PluginProcessLauncher` + `ActionEngine` routing + `EditorBridge` `plugins.*` RPCs in `app-macos/`, and matching `HostAction` (`kind: "plugin"`) + `EditorBridge` support in `app-windows/`.
- Added plugin action picker in `HostActionEditor.svelte`, `PluginsDialog.svelte` settings modal (with copyable Claude Code `~/.claude/settings.json` hook snippet), toolbar `Plugins` button, and i18n strings in `en`/`de`/`uk`.
Checked: `plugin-host` typecheck + 8 tests + build, `editor` svelte-check (0 errors/warnings) + 196 tests + build, `app-macos` full Swift test suite (all green) + `DeckPult` build, `app-windows` 347 xUnit tests (0 failed, 1 skipped), `check-i18n.py` (586 keys in 3 languages), `check-boards.py`. No firmware re-flash required.
Left: Phase 3b (Web Deck PWA) or Phase 6 (Product Polish).

## 2026-12-18 — Phase 4: Host actions, encoders, widgets, auto-switch, Macro Recorder (branch `feat/phase-4-actions`)

Done:
- Implemented all 9 action types across firmware (`TILE_KIND_ENCODER` + `EncoderEvent`), macOS/Windows apps (`ActionEngine`, SHA-256 shell allowlist, `NSWorkspace` auto-switching, live widgets, host two-state toggles), and editor (Macro Recorder, JSON preset export/import, `HostActionEditor`, `WidgetEncoderEditor`).
Checked: all 3 firmware boards + flashed on ES3C35P, simulator, virtual-deck, editor, macOS Swift, Windows xUnit.

## 2026-12-18 — Phase 3 polish: UI redesign, presets, swipes, wallpapers, TE VSync (branch `feat/orientation`)

Done:
- Redesigned tile look (hardware accent strip, crisp borders, dark studio palette) and editor layout/sidebar; fixed page deletion.
- Added 8 starter preset packs (creator: video, audio/podcast, streaming/OBS, photo/design; professional: developer, AI workflow, office/meetings, system/media) in `presets/` and the editor preset dialog.
- Added configurable 4-way swipe bindings per page (`D-047`, default left/right page navigation, editable to next/prev/back/open-page/HID/none) across protocol, firmware, simulator, apps, virtual deck and editor.
- Added 24 procedural abstract wallpapers and page transitions (`D-048`: slide, fade, zoom, none) cached in PSRAM on S3 boards, persistent 48-slot icon cache, 60 MHz QSPI + hardware TE VSync (`GPIO 42`) with scan-order framebuffer on ES3C35P, and interactive 1-to-1 finger-tracked swipes with cancel/rubber-band.
Checked: all 3 firmware boards (`es3c35p`, `waveshare-7b`, `esp32-2424s012`), 115 simulator tests (ASan/UBSan), 187 editor tests + build, 130 virtual-deck tests, macOS Swift tests, 346 Windows xUnit tests, i18n (494 keys in en/de/uk), board profiles. Flashed and verified on ES3C35P.
Left: finer swipe frame-pacing polish deferred; moving on to Phase 4 (host-side actions).

## 2026-12-17 — Orientation firmware on the ES3C35P (branch `feat/orientation`)

Done: commit d03587a (Bluetooth timeout fix and rotation) written to the ES3C35P.
Checked: flash hash verified; the deck links over USB and Bluetooth; layouts with rotation 90 are accepted. After one Bluetooth disconnect
17 s after the app started (cause unknown, back in 2 s), no drop in the next 6 minutes; before the fix "idle" drops came every 2 to 34 minutes.
Left: Oleh has not confirmed the turned picture and touch; a longer Bluetooth run. A redesign of the editor and the tile look, not by this
session, is uncommitted in this worktree and is not in the flashed firmware.

## 2026-12-17 — Screen orientation (branch `feat/orientation`)

Done: the layout says how the deck stands (0, 90, 180, 270 degrees, D-046): protocol, firmware (picture turned in software, touch by
LVGL), both apps, virtual deck, editor ("Whole deck" > "Orientation"; tiles are laid out again when they no longer fit).
Checked: all three firmware builds; 113 simulator, 169 editor, 129 virtual-deck, 178 macOS and 345 Windows tests; i18n, boards.
Left: not flashed and not seen on any board; speed of the turned picture on the 7B unknown. Next task, not started: a tile that opens an app
and switches the deck to a page (owner's example: open Claude, show the page with its commands).

## 2026-12-17 — Join Phase 3 and try it on the ES3C35P (branch `feat/phase-3-integration`)

Done: firmware, macOS app, Windows app and editor of Phase 3 in one branch. With the real ES3C35P the Mac app read the deck's
layout and icons back and the editor inside the app shows them. Fixed on the way: uploaded icons that arrive after the layout
never appeared in the editor; large ones were hidden instead of scaled down; the label of the send button was hardly readable.
The geometry references now cover uploaded icons (case `pictures`), and the editor matches the firmware on all three boards.
Checked: 145 editor, 177 macOS, 343 Windows (1 skipped), 129 virtual-deck and 105 simulator tests; i18n, boards, generated code.
On the ES3C35P the screen looks the same as the editor's preview (owner).
Found and fixed: the deck dropped the Bluetooth data link after 1 to 10 minutes although pings arrived. It took the time before
receiving, so an envelope one millisecond newer made the silence "negative", which read as a very long one. The computer
noticed 15 s later and opened the link again; keys were not affected. Not yet flashed.
The editor sent a changed layout and a new icon to the real deck over USB (0.6 s).
Found by the owner and fixed: tile labels and page names could not be changed, the text field put the old text back while typing.
Component tests now cover it (149 editor tests; new dev dependency happy-dom, MIT).
Left: icons over Bluetooth and Wi-Fi, the Windows app on Windows, the other two boards.

## 2026-12-17 — Icons and layouts on the ES3C35P (branch `feat/phase-3-firmware`)

Done: the Phase 3 firmware runs on the real ES3C35P. Only the app partition was written, so the Bluetooth bond survived.
Checked over USB with the mock host: a layout of 2 pages (103 ms) and 5 icons, 16 864 bytes in 593 ms for the largest
(21 to 31 KB/s up); layout and icons read back identical, also after a restart; `LayoutState` listed the missing icons
correctly. Icon images land in PSRAM (103 KB used); internal memory free at boot 32 332 bytes, largest block 23 540.
99 simulator tests, six firmware environments.
Left: 🔧 how the icons look on the screen (owner), large sends over Bluetooth and Wi-Fi, the 7B and the ESP32-2424S012.

## 2026-12-17 — Risk test R1 on macOS (branch `feat/phase-3-macos`)

Done: ES3C35P with the Phase 2 firmware and the Mac app on macOS 27.3. The app opened the deck's GATT data service while macOS
held the same connection as a keyboard: Hello, HelloAck and pings went through for minutes without USB, MTU 527, keys kept working
(confirmed by the owner). USB: the app found the deck and said Hello within 50 ms. So D-027 holds on macOS.
Found: the first set-up attempt ran while the pairing code was being typed and the next came after 30 s; now after 5 s.
A full-image flash erases the deck's pairing keys; then the computer must forget the deck before it can pair again (status 706).
Left: reconnecting with the app after a power cycle, R1 on Windows, steps 10 and the C3 board.

## 2026-12-17 — Editor, layout and icon definition (branch `feat/phase-3-editor-protocol`)

Done: `docs/EDITOR.md` (layout document, keeping computer and deck in step, icon format, bridge between editor and app);
protocol additions `LayoutState`, `LayoutPageRequest`, `IconRequest` and two error codes (no field changed, version stays 1);
generated code and fixtures; golden icons in `tests/icons`; the virtual deck and the mock host speak all of it.
Decisions D-038, D-039, D-045.
Checked: 128 virtual-deck tests, 228 Windows tests, 112 macOS tests, 53 simulator tests, generated code.
Left: firmware, both apps and the editor (own branches). New dependency of the virtual deck: @noble/hashes 2.5.0 (MIT).

## 2026-12-17 — Join the Phase 2 branches (branch `feat/phase-2-integration`)

Done: merged the virtual deck, firmware, macOS and Windows branches of Phase 2 (pull/7 to pull/13) into one branch, the base
of Phase 3. The only conflict was this journal. The branches themselves stay open for their own review.
Checked: i18n, board profiles, generated code; macOS, Windows, simulator and virtual-deck tests; all firmware envs.
Left: merges into `main` only after the hardware gates of pull/3 to pull/5.

## 2026-12-17 — One large message at a time in the mock host (branch `feat/phase-2-virtual-deck-link`)

Done: the mock host confirms each layout page and the commit with a Ping before it goes on (LINK.md rule 7).
Checked: 98 vitest tests, typecheck, generated code up to date.
Left: the apps follow the same rule when they learn to send layouts.

## 2026-12-17 — Virtual deck on the new link layer (branch `feat/phase-2-virtual-deck-link`)

Done: the virtual deck and the mock host follow `docs/LINK.md`: encrypted Wi-Fi, USB frames behind a pseudo terminal
(`deck --pty`), several links per deck, Wi-Fi set-up over USB. Plain Wi-Fi only with `--insecure` on loopback.
Fixed: `tools/virtual-deck/bin/` was hidden by the root `.gitignore`, so `npm run deck` did not work on a fresh clone.
Checked: 97 vitest tests, among them all golden examples and two runs through a real pseudo terminal.
Left: no mDNS search (uses the address from `WifiConfig`); no Bluetooth link.

## 2026-12-17 — Windows app talks to decks over Bluetooth (branch `feat/phase-2-windows-ble`)

Done: the Windows app finds paired decks that Windows is connected to, subscribes to the data service of `docs/LINK.md` and
opens the same session as over USB. It never scans and never pairs. Wi-Fi can be set up over Bluetooth too. Three
tests that failed now and then under load are fixed. No new NuGet packages; the Windows projects now target
`net8.0-windows10.0.17763.0` (Windows 10 1809), which adds Microsoft's `Microsoft.Windows.SDK.NET.dll` to the app.
Checked: 218 xUnit tests on macOS, 96 runs in a row under load; the GATT code compiles on macOS, the WPF part only in CI.
Left: the GATT code has never run on Windows or against a board. `Microsoft.Windows.SDK.NET.dll` has its own Microsoft licence;
whether the app may ship it under GPL-3.0 without an extra permission must be decided before the first Windows release.

## 2026-12-17 — Windows app connects to decks (branch `feat/phase-2-windows-link`)

Done: the Windows app has the same links as the Mac app: USB ports with Espressif's vendor ID, encrypted Wi-Fi server,
tray entries per deck, Wi-Fi set-up window. Link keys are protected with DPAPI. No new packages.
Checked: 187 xUnit tests on macOS; the WPF part is built by CI.
Left: never run on Windows: COM ports, DPAPI, mDNS, firewall prompt, tray and window need the laptop; no real board.

## 2026-12-17 — Mac app talks to decks over Bluetooth (branch `feat/phase-2-macos-ble`)

Done: the Mac app finds decks that macOS is connected to (it asks every 3 s; it never scans and never pairs), subscribes to
the data service of `docs/LINK.md` and opens the same session as over USB. Wi-Fi can be set up over Bluetooth too.
Bluetooth that is off or not allowed affects only Bluetooth links.
Checked: 112 Swift tests, among them 18 for Bluetooth with a fake system side; the built app starts and reaches "powered on".
Left: never run against a board. Started from a terminal, the app first restarts itself through an undocumented macOS
function, because macOS otherwise ends it when it uses Bluetooth; a signed `.app` bundle will not need that. The
Bluetooth permission text is English only until that bundle exists.

## 2026-12-17 — Fix the macOS test crash in CI (branch `feat/phase-2-macos-link`)

Done: the app's tests crashed (signal 10) in CI when a serial port was opened. Debug builds of Swift 6.3 (Xcode 26.4 to 26.6)
miscompile an async closure that returns a tuple with an existential inside a `Result`; the closure now returns a struct.
Checked: in CI with Xcode 26.6 the old code crashed in 8 of 8 runs, the same rewrite in 0 of 8. Xcode 26.0 to 26.3, release
builds and the local Swift 6.4 never crashed.
Left: nothing.

## 2026-12-17 — macOS app connects to decks (branch `feat/phase-2-macos-link`)

Done: the Mac app finds decks on USB (Espressif ports only) and accepts them over encrypted Wi-Fi, shows them in the menu,
and has a window to set a deck up for Wi-Fi. Link keys are in the Keychain. Bluetooth has its place but no code yet.
Checked: 94 Swift tests; the running app exchanged Hello, HelloAck and Ping/Pong with the virtual deck behind a pseudo
terminal; the app's Wi-Fi server did the same with the virtual deck on loopback for 17 s.
Left: not seen by eye (menu, set-up window); no real board; Keychain, Bonjour and the macOS network prompts not exercised;
no way yet to remove a deck that is not connected by cable.

## 2026-12-17 — Firmware exchanges data over Bluetooth (branch `feat/phase-2-firmware-ble`)

Done: the deck offers the data service of `docs/LINK.md` next to its Bluetooth keyboard, only on an encrypted and authenticated
connection. Key reports go first; app data is sent with the room that is left. Wi-Fi can be set up over Bluetooth. The
simulator runs the same code, with lost pieces, full buffers and reconnects in the tests. R1 steps are in
`firmware/README.md`.
Checked: 53 simulator tests (ASan/UBSan), all six firmware builds without warnings. The round board keeps 608 KB of flash.
Left: no board has run this. To check with R1: NimBLE stores 8 subscriptions for all paired computers, and three paired
computers may need 9; the deck would then forget the oldest computer (D-037 promises three). This was so before this change.

## 2026-12-17 — USB and Wi-Fi links in the firmware (branch `feat/phase-2-firmware-link`)

Done: frames on the USB data port, shared safely with the log; encrypted Wi-Fi link with mDNS, back-off and settings in
NVS; one link manager for all transports (best link, Hello / Ping, 15 s timeout, interrupted uploads); Wi-Fi icon; key
events go to the host. The same code runs in the simulator, which can also open a pseudo terminal (`--pty`).
New simulator-only dependency: mbedTLS 3.6.7 (Apache-2.0).
Checked: CTest 51/51 with ASan and UBSan (golden examples, lost and damaged frames, a real pseudo terminal session), six
firmware builds without warnings. Nothing was run on a board.
Left: the ESP32-2424S012 is built without the Wi-Fi link: the image is 108 KB larger than its app slot, and the estimated
free memory (40-60 KB) is too small for a full layout page. USB ports, joining a network, mDNS and free memory need boards.

## 2026-12-17 — Link layer definition (branch `feat/phase-2-link-protocol`)

Done: `docs/LINK.md`: sessions, USB frames that share the port with the text log, Wi-Fi discovery, encryption with a key
per deck (D-025, D-026); protocol additions `WifiConfig`, `WifiStatus`, `HelloAck.host_id` (no version bump: nothing
was released); golden examples in `tests/link-vectors.json`, checked in CI.
Checked: the examples were recomputed with independent Python libraries (cobs, cryptography) and match; all existing
protocol fixtures and tests pass.
Left: implementations in the virtual deck, both apps and the firmware. Bluetooth data waits for risk test R1.

## 2026-12-17 — ES3C35P checked on the device (branch `fix/phase-1-es3c35p-gate`)

Done: first run on a real board, test screen of `feat/phase-1-hid`. The owner confirmed: colours and inversion, the outline on
the outermost pixels on all four sides, touch in all corners and while dragging, no flicker or tearing (risk R3 at 40 MHz),
Cmd+Space over USB, pairing with the 6-digit code on macOS, Cmd+Space over Bluetooth, reconnecting after a power cycle.
From the log: 5 touch points, 16 MB flash, 8 MB PSRAM usable. The boot log now shows internal memory and PSRAM separately
(Arduino's getFreeHeap() counts internal memory only).
Checked: on the device; `es3c35p-test` build.
Left: the same check on the 7B and the ESP32-2424S012. The default layout, typing and long use are not checked yet.

## 2026-12-17 — HID over USB and Bluetooth (branch `feat/phase-1-hid`)

Done: hotkeys, text (US layout) and media keys over USB (S3 boards) and Bluetooth (all boards); release of held keys
after any disconnect; pairing with a random 6-digit code on the screen (LE Secure Connections, D-037); link icons and a
"no computer connected" hint; a Cmd+Space button in the `-test` firmware.
Checked: CTest 45/45 with ASan and UBSan (report sequences, disconnect mid-press, invalid layouts, pairing screen on each
board), six firmware builds, screenshots by eye. USB, Bluetooth and pairing themselves have not run on a board.
Left: everything that needs a board, above all free heap on the ESP32-2424S012 (estimated 50-100 KB, R2). A text action
types at most about 127 characters, and only characters of a US keyboard.

## 2026-12-17 — Tile grid and storage (branch `feat/phase-1-layout-store`)

Done: deck core (layout upload, folders, toggles, live values, settings) that behaves like the virtual deck; layouts and
settings on LittleFS, safe against power loss; grid, ring, carousel and single-widget pages; fonts with German and
Ukrainian letters; default layout with Cmd+Space, media keys and a Volume folder; brightness and sleep; new partition
table for the ESP32-2424S012 with two 1.75 MB app slots.
Checked: CTest 35/35 with ASan and UBSan (power loss at every flash write step, corrupt files, scripted touches), six
firmware builds, screenshots by eye. Nothing was run on a board.
Left: key presses are only logged until HID is added. To check on the devices: LittleFS across a power cycle, free heap
on the C3, touch timing. The new C3 partition table needs a full erase before the first flash.

## 2026-12-17 — Display and touch (branch `feat/phase-1-display-touch`)

Done: esp_lcd drivers for the RGB (7B), QSPI ST77922 (ES3C35P) and SPI GC9A01 (2424S012) panels; GT911, ST77922 and
CST816 touch; 7B IO expander with a guard that keeps USB connected; backlight; all pins and timings generated from the
board profile; `-test` firmware per board with colour areas, edge outline and a touch marker.
Checked: six firmware builds, CTest 14/14 (driver logic, fixtures, screenshots). The ES3C35P init table equals its
source, all 63 commands. Nothing was run on a board.
Left: hardware gate on all three boards. ESP32-2424S012 firmware already fills 64 % of its app partition: BLE needs a
new partition table (R2). Tear sync on the ES3C35P (TE pin) is not used yet (R3).

## 2026-12-17 — Board profiles (branch `feat/phase-1-board-profiles`)

Done: pins, timings, bus settings and touch data for all three Tier 1 boards, each with sources and open doubts in
`notes`; `scripts/check-boards.py` (fields, pin conflicts, reserved pins) in CI.
Checked: pins compared with the vendor's own source files (7B, ES3C35P) and with a community board definition
(2424S012); the checker rejects an injected pin conflict. Nothing was tested on a board.
Left: to verify on the devices: 7B pixel clock (24 or 30 MHz), ES3C35P colour inversion and flash size, 2424S012 colour
order and touch chip.

## 2026-12-17 — Phase 0 foundation (branch `feat/phase-0-foundation`)

Done: protocol v0 with code generation for C, Swift, C# and TypeScript and 18 golden fixtures; firmware skeleton for the
three Tier 1 boards; LVGL simulator with screenshots; virtual DeckPult with scripted presses; macOS menu-bar and Windows
tray shells; editor scaffold; i18n check; CI workflow.
Checked locally on macOS: firmware builds for all three boards, CTest 7/7, Swift 9/9, C# 46/46, virtual deck 45/45,
editor 4/4 + build, generated code up to date, i18n. The simulator also passes in an Ubuntu container.
GitHub Actions: all 9 jobs pass.
Left:
- The Windows app was compiled, not started. The macOS menu-bar item was not checked by eye.
- No display or touch driver yet: firmware renders into a discarded buffer (pins need vendor sources, Phase 1 gate).
- ESP32-2424S012: 60 % of the default app partition is used before any BLE stack; it will need its own partition table (R2).
- Open before the protocol freeze (end of Phase 2): the web deck (D-090) runs every action on the host, but HID tiles
  send no `KeyEvent` today.
