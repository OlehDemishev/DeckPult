# Left for the Windows app

Oleh's word, 2027-01-02: do all remaining code, Windows included. The Mac app is the reference; nothing is added that it does not
have. Compared by code with `main` after pull/99. One module = one PR, in this order.

## To build

1. ~~**Deck screen settings**~~ (2027-01-02; logic in `DeckPult.Core`): brightness, sleep, language; dark, light, as Windows, or on a schedule; the
   colour key of the side strip; night dimming; the time for the status bar; the clock while asleep; `light` for the editor.
2. ~~**Settings window**~~ (2027-01-02):: General (open at login, language, version and update check, data folder) and Decks (the above, screen
   off and wake, pages follow apps). Only one copy of the app runs.
3. ~~**Live values in the editor's preview** (`tiles.get`, `tiles.changed`).~~ (2027-01-02)
4. ~~**`system-media` on Windows**~~ (2027-01-02):: volume, microphone, the figures of the statistics pages, what plays.
5. ~~**Weather panel**~~ (2027-01-02):: the service and its settings.
6. ~~**Settings, the rest**~~ (2027-01-02):: pages by app, approved commands, plugins.
7. ~~**Tray menu**~~ (2027-01-02):: show a page, brightness, follow apps, smart home.
8. ~~**First-run guide**~~ (2027-01-02):.
9. ~~**Firmware update over USB**~~ (2027-01-02):.
10. ~~**DeckPult on a new board**~~ (2027-01-02): (esptool).
11. ~~**Web deck and iPad**~~ (2027-01-02):: the app serves the page, and presses keys for decks without USB or Bluetooth keyboard.
12. **Questions from Claude on the deck** (D-071): **left out on 2027-01-02.** On the Mac the reference itself is off and was
    never tried with the real Claude app or a deck, and whether DeckPult may switch Claude's accessibility mode on by itself
    is not decided (docs/CLAUDE-QUESTIONS.md, "Open"). A copy reading Claude's Windows window through UI Automation would be
    built blind. It comes after that trial on the Mac.
13. ~~**Packaging**~~ (2027-01-02): own icon, `scripts/package-windows.ps1` (folder with its own Node.js, D-049). No release.
    The script has not run yet: it needs Microsoft's .NET 8 SDK, which the RedmiBook does not have.

## Already there

- The "open application and switch page" key, the muted volume tile, window management (never run on a real computer).
- "next" on the side strips needs nothing: the deck presses the music keys itself, and Windows hands them to browsers too.

## Checks

Unit tests run on the Mac and in CI (windows-latest). On Oleh's RedmiBook (no deck connected): build, tests and a look at the
windows. Everything that needs a deck on that laptop is a hand check for Oleh.
