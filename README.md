# DeckPult

Open-source Stream Deck–style controller for ESP32 touch-screen boards. Turn a cheap ESP32 display into a desk deck:
hotkeys, macros, app launchers, live widgets, Claude Code controls, smart home — over USB, Bluetooth or Wi-Fi.

> Status: preparing the first Mac release (0.1.0). Scope: `docs/SPEC.md`; what is left: `docs/LEFT-MAC.md`.

**Install on a Mac** (Apple silicon), once there is a release: download the `.dmg` from GitHub's Releases, drag DeckPult to
Applications and start it; the guide does the rest. Notes: `docs/releases/`.

- Works with many ESP32 boards via board profiles (`docs/BOARDS.md`).
- macOS and Windows apps with a full visual editor; any other device can use it as a Bluetooth/USB keyboard.
- Plugins: Claude Code, Gemini, system & media, mail, window management, Matter, Tuya, Home Assistant.

## Privacy

DeckPult has no account, no server and no statistics; its makers receive nothing. Layouts, commands and settings stay on your
computer and your deck, passwords and keys in the Mac's Keychain. The app contacts others only for what you use:

- **Weather:** Open-Meteo gets the city you type and then its coordinates. The computer's own location is never read.
- **Check for Updates:** GitHub is asked for the latest release when you press the button.
- **Mail and Home Assistant:** your own servers, with the access you entered.
- **Quick prompts:** open Gemini, Claude or ChatGPT in your browser with your text.

A deck stores the name and password of your Wi-Fi, readable for whoever holds it. Before you give a deck away, choose
"Turn off Wi-Fi on the deck" in the app, which deletes them, or better, erase the board's flash.

License: GPL-3.0 (see `LICENSE`).
