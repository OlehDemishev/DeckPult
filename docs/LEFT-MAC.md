# Left for the first Mac release (0.1.0)

In build order. Scope is `docs/SPEC.md`; nothing is added to it.

## Agent can do
1. ~~Issue 91: the Mac asks for a known deck itself; the guide says that the cable works~~ (2026-12-30).
2. ~~Security checklist for what came after the audit (web deck), the two open smart-home findings~~ (2026-12-30).
3. ~~Version, release notes (`docs/releases/0.1.0.md`), install text in `README.md`~~ (2026-12-30).
4. Local signed build of `main`, installed and checked on the Mac mini.

## Only Oleh, in this order
1. Make the release key for firmware and keep it (docs/FIRMWARE-UPDATE.md, "Signature"). Without it the released app cannot
   update decks.
2. A "Developer ID Application" certificate and `xcrun notarytool store-credentials` (app-macos/README.md, "Release"). Without
   them other Macs warn before they open the app.
3. On GitHub: turn on "Private vulnerability reporting" and Dependabot alerts.
4. Before boards are handed out: an own USB product ID from Espressif (github.com/espressif/usb-pids).
5. Publish: run `scripts/release-mac.sh 0.1.0` with the three variables, then the `gh release create` command it prints.

## Not part of this release
Windows (being built now, docs/LEFT-WINDOWS.md), the web flasher page (where to publish it is open), the iPhone app's own release,
the ESP32-2424S012 hardware gate (the release notes say it was never run).
