import AppKit
import DeckPultCore
import SwiftUI

/// Menu-bar shell. Phase 0: name, connection state and Quit only; transports and the editor come in later phases.
@main
struct DeckPultApp: App {
    private let strings: Strings

    init() {
        do {
            strings = try Strings.system()
        } catch {
            fatalError("DeckPult was built without its string catalogs: \(error)")
        }
        // Menu-bar only: no Dock icon, no main window.
        NSApplication.shared.setActivationPolicy(.accessory)
    }

    var body: some Scene {
        MenuBarExtra(strings["app.name"], systemImage: "square.grid.3x2") {
            Text(strings["app.name"])
            Text(strings["menu.no_device"])
            Divider()
            Button(strings["menu.quit"]) { NSApplication.shared.terminate(nil) }
                .keyboardShortcut("q")
        }
    }
}
