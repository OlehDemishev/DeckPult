#if DEBUG
import AppKit
import SwiftUI

/// Developer setting `DECKPULT_WINDOW_PICTURES=<folder>`: writes the setup windows, every Settings section and the menu
/// bar panel as PNG files and quits. They are drawn
/// by the app itself, so this needs no screen recording permission.
@MainActor
enum WindowPictures {
    static func write(model: AppModel, to folder: URL) async {
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        // Time for a deck on `DECKPULT_SERIAL_PATH` to connect.
        try? await Task.sleep(for: .seconds(3))
        for step in GuideView.Step.allCases {
            await write(GuideView(model: model, dismiss: {}, step: step), to: folder.appending(path: "guide-\(step).png"))
        }
        await write(BoardSetupView(model: model, dismiss: {}), to: folder.appending(path: "board.png"))
        for section in SettingsSection.allCases {
            await write(SettingsView(model: model, start: section).frame(width: 780, height: 620),
                        to: folder.appending(path: "settings-\(section).png"))
        }
        await write(MenuPanel(model: model), to: folder.appending(path: "menu.png"))
        NSApplication.shared.terminate(nil)
    }

    private static func write(_ view: some View, to file: URL) async {
        let window = NSWindow(contentViewController: NSHostingController(rootView: view.background(Color(nsColor: .windowBackgroundColor))))
        window.isReleasedWhenClosed = false
        window.orderFront(nil)
        try? await Task.sleep(for: .milliseconds(400))
        if let content = window.contentView, let picture = content.bitmapImageRepForCachingDisplay(in: content.bounds) {
            content.cacheDisplay(in: content.bounds, to: picture)
            try? picture.representation(using: .png, properties: [:])?.write(to: file)
        }
        window.close()
    }
}
#endif
