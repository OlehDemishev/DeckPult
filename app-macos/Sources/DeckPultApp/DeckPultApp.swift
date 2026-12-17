import AppKit
import DeckPultCore
import DeckPultLink
import SwiftUI

/// Entry point. A bare executable started from a shell (`swift run`) is first made responsible for itself, so that
/// macOS judges its Bluetooth use by its own Info.plist and not by the terminal's (see `ProcessResponsibility`).
@main
enum Launcher {
    static func main() {
        ProcessResponsibility.becomeOwnResponsibleProcessIfNeeded()
        DeckPultApp.main()
    }
}

/// Menu-bar shell: connected decks, their links, and Wi-Fi set-up. Transports live in DeckPultLink.
struct DeckPultApp: App {
    @NSApplicationDelegateAdaptor private var delegate: AppDelegate

    var body: some Scene {
        MenuBarExtra(delegate.model.strings["app.name"], systemImage: "square.grid.3x2") {
            DeckMenu(model: delegate.model)
        }
    }
}

/// Starts the link layer at launch, follows sleep and wake, and closes every link on quit.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model: AppModel

    override init() {
        do {
            model = AppModel(strings: try Strings.system())
        } catch {
            fatalError("DeckPult was built without its string catalogs: \(error)")
        }
        super.init()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        // Menu-bar only: no Dock icon, no main window.
        NSApplication.shared.setActivationPolicy(.accessory)
        NSWorkspace.shared.notificationCenter.addObserver(
            self, selector: #selector(didWake), name: NSWorkspace.didWakeNotification, object: nil)
        Task { await model.links.start() }
    }

    func applicationWillTerminate(_ notification: Notification) {
        model.links.stop()
    }

    @objc private func didWake(_ notification: Notification) {
        model.links.systemDidWake()
    }
}

@MainActor
final class AppModel {
    let strings: Strings
    let links = LinkCoordinator()
    private var wifiWindows: [String: NSWindow] = [:]
    private var closeHandlers: [String: WindowCloseHandler] = [:]

    init(strings: Strings) {
        self.strings = strings
    }

    /// The name a deck is shown with.
    func name(of device: DeckDevice) -> String { device.id }

    func openWifiSetup(for deviceId: String) {
        if let window = wifiWindows[deviceId] {
            window.makeKeyAndOrderFront(nil)
        } else {
            let view = WifiSetupView(model: self, deviceId: deviceId) { [weak self] in self?.wifiWindows[deviceId]?.close() }
            let window = NSWindow(contentViewController: NSHostingController(rootView: view))
            window.title = strings["wifi.title", ["name": deviceId]]
            window.styleMask = [.titled, .closable]
            window.isReleasedWhenClosed = false
            window.center()
            // Closing drops the view and with it anything typed into it (the password is never kept).
            let handler = WindowCloseHandler { [weak self] in
                self?.wifiWindows[deviceId]?.contentViewController = nil
                self?.wifiWindows[deviceId] = nil
                self?.closeHandlers[deviceId] = nil
            }
            window.delegate = handler
            closeHandlers[deviceId] = handler
            wifiWindows[deviceId] = window
            window.makeKeyAndOrderFront(nil)
        }
        NSApplication.shared.activate()
    }
}

/// Runs a closure when its window closes.
@MainActor
final class WindowCloseHandler: NSObject, NSWindowDelegate {
    private let onClose: () -> Void
    init(onClose: @escaping () -> Void) { self.onClose = onClose }
    func windowWillClose(_ notification: Notification) { onClose() }
}

struct DeckMenu: View {
    let model: AppModel
    private var strings: Strings { model.strings }

    var body: some View {
        let devices = model.links.registry.devices
        if devices.isEmpty {
            Text(strings["menu.no_device"])
        }
        ForEach(devices) { device in
            let name = model.name(of: device)
            Menu(strings["device.linked", ["name": name, "link": strings[device.activeLink.stringKey]]]) {
                if device.firmwareMismatch {
                    Text(strings["device.update_needed", ["name": name]])
                }
                Button(strings["wifi.menu"]) { model.openWifiSetup(for: device.id) }
                    .disabled(!device.links.contains { WifiService.setupLinks.contains($0) })
            }
        }
        Divider()
        Button(strings["menu.quit"]) { NSApplication.shared.terminate(nil) }
            .keyboardShortcut("q")
    }
}
