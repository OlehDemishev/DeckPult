import AppKit
import DeckPultCore
import DeckPultEditorHost
import DeckPultLayouts
import DeckPultLink
import SwiftUI
import os

/// Entry point. A bare executable started from a shell (`swift run`) is first made responsible for itself, so that
/// macOS judges its Bluetooth use by its own Info.plist and not by the terminal's (see `ProcessResponsibility`).
@main
enum Launcher {
    /// Held until the process ends.
    @MainActor private static var instance: InstanceLock?

    @MainActor static func main() {
        // For scripts/release-mac.sh: before anything that a running DeckPult or its data could notice.
        if CommandLine.arguments.contains("--check-bundle") { exit(checkBundle() ? 0 : 1) }
        ProcessResponsibility.becomeOwnResponsibleProcessIfNeeded()
        // After the relaunch above, which would give the lock up.
        switch InstanceLock.acquire(in: AppModel.dataFolder) {
        case .acquired(let lock):
            instance = lock
        case .heldByOther:
            OpenSettingsRequest.post(dataFolder: AppModel.dataFolder)
            FileHandle.standardError.write(Data("DeckPult is already running; its Settings window opens.\n".utf8))
            exit(0)
        case .unavailable(let code):
            Logger(subsystem: "org.deckpult.app", category: "app").error("no instance lock (errno \(code))")
        }
        DeckPultApp.main()
    }
}

extension Launcher {
    /// Says whether every part the app needs is inside its own bundle.
    @MainActor private static func checkBundle() -> Bool {
        let parts: [(String, Bool)] = [
            ("app bundle", PluginHostProcess.appBundle != nil),
            ("texts", (try? Strings.bundledCatalogs())?.count == Bundle.main.localizations.count),
            ("editor", EditorFiles(root: EditorFiles.bundledRoot(), missingTitle: "", missingMessage: "").root != nil),
            ("web deck", WebDeckFiles(folder: EditorFiles.bundledWebDeck()) != nil),
            ("node", PluginHostProcess.findNode() != nil),
            ("plugin host", PluginHostProcess.findScript() != nil),
        ]
        let images = BoardImages(folder: AppModel.boardImagesFolder)
        print("DeckPult \(AppModel.appVersion)")
        print("  firmware for: \(FirmwareLibrary(folder: AppModel.firmwareFolder).boards.joined(separator: ", "))")
        print("  sets up new boards: \(BoardFlasher.findEsptool() == nil ? "" : images.boards.map(\.id).joined(separator: ", "))")
        for (name, found) in parts { print("  \(name): \(found ? "ok" : "MISSING")") }
        return parts.allSatisfy(\.1)
    }
}

/// Menu-bar shell: connected decks, their links, Wi-Fi set-up and the layout editor. Transports live in DeckPultLink,
/// layouts in DeckPultLayouts, the editor window in DeckPultEditorHost.
struct DeckPultApp: App {
    @NSApplicationDelegateAdaptor private var delegate: AppDelegate

    var body: some Scene {
        // Hidden by choice, but back while a plugin waits on the user.
        MenuBarExtra(isInserted: Binding(
            get: { delegate.model.preferences.value.menuBarIcon != .hidden || !delegate.model.plugins.requests.waiting.isEmpty
                || KeyPermission.shared.refused },
            set: { _ in })) {
            MenuPanel(model: delegate.model)
        } label: {
            MenuBarIcon(model: delegate.model)
        }
        .menuBarExtraStyle(.window)
    }
}

/// Starts the link layer at launch, follows sleep and wake, and closes every link on quit.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model: AppModel
    private var openSettingsObserver: NSObjectProtocol?
    private var appearanceObserver: NSKeyValueObservation?

    override init() {
        do {
            let preferences = AppPreferences.load(from: AppModel.dataFolder)
            model = AppModel(strings: try Strings.system(preferences: preferences), preferences: preferences)
        } catch {
            fatalError("DeckPult was built without its string catalogs: \(error)")
        }
        super.init()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        // Menu-bar only: no Dock icon, no main window.
        NSApplication.shared.setActivationPolicy(.accessory)
        EditMenu.install(strings: model.strings)
        openSettingsObserver = OpenSettingsRequest.observe(dataFolder: AppModel.dataFolder) { [weak self] in
            self?.model.openSettings()
        }
        NSWorkspace.shared.notificationCenter.addObserver(
            self, selector: #selector(didWake), name: NSWorkspace.didWakeNotification, object: nil)
        // Before the links start, so the first LayoutState and KeyEvent of every deck are seen.
        model.layouts.start()
        model.side.start()
        model.weather.start()
        // Decks that follow this Mac's appearance; also when it changes by itself in the evening.
        appearanceObserver = NSApp.observe(\.effectiveAppearance, options: [.initial]) { [weak self] app, _ in
            MainActor.assumeIsolated {
                self?.model.displaySettings.macIsLight = app.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) != .darkAqua
            }
        }
        model.displaySettings.start()
        model.firmware.start()
        model.actions.start()
        model.appWatcher.start()
        model.startPlugins()
        // The guide says what Bluetooth is for before macOS asks.
        let guide = model.preferences.value.wantsGuide(hasDecks: !model.layouts.decks.isEmpty)
        Task { await model.links.start(bluetooth: !guide) }
        if guide { model.openGuide() }
        #if DEBUG
            // Developer setting: open the editor window at launch.
            if ProcessInfo.processInfo.environment["DECKPULT_OPEN_EDITOR"] == "1" { model.openEditor() }
            if let folder = ProcessInfo.processInfo.environment["DECKPULT_WINDOW_PICTURES"], !folder.isEmpty {
                Task { await WindowPictures.write(model: model, to: URL(filePath: folder, directoryHint: .isDirectory)) }
            }
            // Developer setting: open the Settings window at launch.
            // "1" or a section such as "decks".
            // Developer setting: the menu bar panel in a window of its own, for screenshots.
            if ProcessInfo.processInfo.environment["DECKPULT_SHOW_MENU_PANEL"] == "1" {
                let window = NSWindow(contentViewController: NSHostingController(rootView: MenuPanel(model: model)))
                window.title = model.strings["app.name"]
                window.styleMask = [.titled]
                window.isReleasedWhenClosed = false
                window.center()
                window.makeKeyAndOrderFront(nil)
            }
            // Developer setting: the window with the web deck's code.
            if ProcessInfo.processInfo.environment["DECKPULT_OPEN_WEB_DECK"] == "1" { model.openWebDeck() }
            if let value = ProcessInfo.processInfo.environment["DECKPULT_OPEN_SETTINGS"] {
                model.openSettings(at: SettingsSection(rawValue: value) ?? .general)
            }
        #endif
    }

    /// Opening the running app (Finder, Spotlight) starts no second copy: macOS only tells this one. Without it nothing would show.
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        if !hasVisibleWindows { model.openSettings() }
        return true
    }

    func applicationWillTerminate(_ notification: Notification) {
        model.closeEditor()
        model.stopPlugins()
        model.appWatcher.stop()
        model.actions.stop()
        model.side.stop()
        model.weather.stop()
        model.displaySettings.stop()
        model.firmware.stop()
        model.layouts.stop()
        model.links.stop()
    }

    @objc private func didWake(_ notification: Notification) {
        model.links.systemDidWake()
        model.weather.systemDidWake()
    }
}

@MainActor
final class AppModel {
    let strings: Strings
    let preferences: Preferences
    let links = AppModel.makeLinks()
    let layouts: LayoutSync
    let actions: ActionEngine
    let plugins: PluginHub
    let pluginLauncher = PluginHostProcess()
    let appWatcher: ActiveAppWatcher
    let side = MacSideControls()
    let weather: WeatherService
    let displaySettings: DeckDisplaySettingsService
    let firmware: FirmwareUpdater
    let flasher: BoardFlasher
    private var settingsWindow: NSWindow?
    private var boardWindow: NSWindow?
    private var boardWindowHandler: WindowCloseHandler?
    private var guideWindow: NSWindow?
    private var guideWindowHandler: WindowCloseHandler?
    private var editor: EditorWindowController?
    private var webDeckWindow: NSWindow?
    private var wifiWindows: [String: NSWindow] = [:]
    private var closeHandlers: [String: WindowCloseHandler] = [:]

    /// Developer setting (debug builds only): keep documents and icons in this folder instead of
    /// `~/Library/Application Support/DeckPult`.
    static let dataFolderVariable = "DECKPULT_DATA_DIR"

    /// Set only when the developer setting moves the data folder.
    private static var customDataFolder: URL? {
        #if DEBUG
            if let path = ProcessInfo.processInfo.environment[dataFolderVariable], !path.isEmpty {
                return URL(filePath: path, directoryHint: .isDirectory)
            }
        #endif
        return nil
    }

    /// Developer setting (debug builds only): "<device id>.<key>" of a web deck, as in its address after "#". The copy then
    /// knows that deck, keeps keys in memory and leaves USB, Bluetooth and the Keychain alone.
    private static func makeLinks() -> LinkCoordinator {
        let webDeck = WebDeckFiles(folder: EditorFiles.bundledWebDeck())
        #if DEBUG
            if let deck = ProcessInfo.processInfo.environment["DECKPULT_WEB_DECK"].flatMap(WebDeckInvitation.parse) {
                let store = InMemoryLinkKeyStore(keys: [deck.deviceId: deck.key], hostId: UUID().uuidString.lowercased())
                return LinkCoordinator(store: store, webDeck: webDeck, boards: false)
            }
        #endif
        return LinkCoordinator(webDeck: webDeck)
    }

    static var dataFolder: URL { customDataFolder ?? DocumentStore.defaultRoot() }

    /// The update files in the app (scripts/release-mac.sh). Developer setting (debug builds only): another folder.
    static var firmwareFolder: URL? {
        #if DEBUG
            if let path = ProcessInfo.processInfo.environment["DECKPULT_FIRMWARE_DIR"], !path.isEmpty {
                return URL(filePath: path, directoryHint: .isDirectory)
            }
        #endif
        return Bundle.main.resourceURL?.appending(path: "Firmware", directoryHint: .isDirectory)
    }

    /// The complete images for new boards. Developer setting (debug builds only): another folder.
    static var boardImagesFolder: URL? {
        #if DEBUG
            if let path = ProcessInfo.processInfo.environment["DECKPULT_BOARDS_DIR"], !path.isEmpty {
                return URL(filePath: path, directoryHint: .isDirectory)
            }
        #endif
        return Bundle.main.resourceURL?.appending(path: "Boards", directoryHint: .isDirectory)
    }

    /// Notes that this app has Claude's accessibility mode on (`ClaudeAppWindow`).
    private static var claudeMarker: URL { dataFolder.appending(path: "claude-accessibility.json", directoryHint: .notDirectory) }

    static var appVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0-dev"
    }

    init(strings: Strings, preferences: AppPreferences) {
        self.strings = strings
        self.preferences = Preferences(root: Self.dataFolder, value: preferences, launchLanguage: strings.language)
        let root = Self.dataFolder
        layouts = LayoutSync(store: DocumentStore(root: root), registry: links.registry, defaultName: { deviceId in
            // "dp-0a1b2c3d4e5f" -> "DeckPult 4E5F"
            strings["shell.deck.default_name", ["suffix": String(deviceId.suffix(4)).uppercased()]]
        })
        let engine = ActionEngine(
            store: HostActionStore(root: root),
            registry: links.registry,
            executor: MacOSActionExecutor(),
            mutedText: strings["shell.tile.muted"]
        )
        // A copy with its own data folder must not touch the settings of the real one.
        let service = KeychainPluginSettingsStore.defaultService + (Self.customDataFolder == nil ? "" : ".dev")
        let hub = PluginHub(storeRoot: root, registry: links.registry,
                            settingsStore: KeychainPluginSettingsStore(service: service), language: strings.language) { [weak engine] in
            engine?.notifyAllPluginTilesAppear()
        }
        hub.hostProblem = { [pluginLauncher] in pluginLauncher.problem?.rawValue }
        engine.plugins = hub
        ClaudeAppWindow.cleanUp(marker: Self.claudeMarker)
        if preferences.claudeQuestions {
            let window = ClaudeAppWindow(marker: Self.claudeMarker)
            hub.questions = DeckQuestions(registry: links.registry, window: window, texts: .init(
                title: strings["shell.question.title"], back: strings["shell.question.back"], next: strings["shell.question.next"],
                open: strings["shell.question.open"], elsewhere: strings["shell.question.elsewhere"],
                notSent: strings["shell.question.not_sent"], openApp: strings["shell.question.open_app"]
            )) { [weak engine] in engine?.claudePages(of: $0) ?? [] }
            hub.questions?.start()
        }
        engine.side = side
        weather = WeatherService(root: root, language: strings.language) { strings[$0, $1] }
        displaySettings = DeckDisplaySettingsService(root: root, registry: links.registry, language: strings.language)
        firmware = FirmwareUpdater(registry: links.registry, library: FirmwareLibrary(folder: Self.firmwareFolder))
        flasher = BoardFlasher(images: BoardImages(folder: Self.boardImagesFolder), esptool: BoardFlasher.findEsptool(),
                               hold: { [links] in $0 ? links.holdUSB() : links.releaseUSB() },
                               isKnown: { [layouts, links] id in
                                   layouts.deck(id) != nil || links.registry.devices.contains { $0.id == id }
                               })
        engine.weather = weather
        actions = engine
        plugins = hub
        appWatcher = ActiveAppWatcher { bundleId, appName in
            engine.handleActiveAppChanged(bundleId: bundleId, appName: appName)
        }
    }

    func startPlugins() {
        do {
            try plugins.start()
            Task { [weak self] in
                guard let self else { return }
                let port = await self.plugins.waitUntilReady()
                if port > 0 { self.pluginLauncher.start(port: port, token: self.plugins.token) }
            }
        } catch {
            // Non-fatal: decks still work without plugins.
            Logger(subsystem: "org.deckpult.app", category: "plugins")
                .error("plugin server cannot start: \(error.localizedDescription, privacy: .public)")
        }
    }

    func stopPlugins() {
        plugins.questions?.stop()
        pluginLauncher.stop()
        plugins.stop()
    }

    /// The name a deck is shown with: the user's, or the default one.
    func name(of deviceId: String) -> String {
        layouts.deck(deviceId)?.name
            ?? strings["shell.deck.default_name", ["suffix": String(deviceId.suffix(4)).uppercased()]]
    }

    /// Opens the editor window (one for all decks), with `deviceId` chosen if given.
    func openEditor(selecting deviceId: String? = nil) {
        // SwiftUI may have rebuilt the main menu since launch.
        EditMenu.install(strings: strings)
        if let editor {
            editor.show(selecting: deviceId)
            return
        }
        var devServer: URL?
        #if DEBUG
            devServer = EditorDevServer.url(from: ProcessInfo.processInfo.environment[EditorDevServer.variable])
        #endif
        let files = EditorFiles(root: EditorFiles.bundledRoot(), missingTitle: strings["shell.editor.title"],
                                missingMessage: strings["shell.editor.missing"])
        let layouts = layouts
        let actions = actions
        let plugins = plugins
        let wifi = links.wifi
        let display = displaySettings
        let registry = links.registry
        let info = EditorBridge.AppInfo(appVersion: Self.appVersion, language: strings.language)
        let controller = EditorWindowController(
            files: files, devServer: devServer, title: strings["shell.editor.title"],
            makeBridge: { post in
                EditorBridge(sync: layouts, actions: actions, plugins: plugins, listApps: { InstalledApps.list() }, info: info,
                             isLight: { display.isLight($0) },
                             tiles: { Array((registry.tileValues[$0] ?? [:]).values) },
                             forgetKey: { deviceId in try await wifi.forget(deviceId: deviceId) }, post: post)
            })
        controller.onClose = { [weak self] in self?.editor = nil }
        editor = controller
        registry.onTileValues = { [weak self] in self?.editor?.bridge.tilesChanged($0) }
        display.onAppearanceChange = { [weak self] in self?.editor?.bridge.appearanceChanged() }
        controller.show(selecting: deviceId)
    }

    /// The editor with its "Smart home" window: devices and how to add one.
    func openSmartHome() {
        openEditor()
        editor?.bridge.openSmartHome()
    }

    /// The editor with its ready-made pages, for a deck.
    func openPresets(for deviceId: String) {
        openEditor(selecting: deviceId)
        editor?.bridge.openPresets()
    }

    /// The setup guide. Once closed it does not open by itself again.
    func openGuide() {
        if guideWindow == nil {
            let view = GuideView(model: self) { [weak self] in self?.guideWindow?.close() }
            let window = NSWindow(contentViewController: NSHostingController(rootView: view))
            window.title = strings["guide.title"]
            window.styleMask = [.titled, .closable]
            window.isReleasedWhenClosed = false
            window.center()
            let handler = WindowCloseHandler { [weak self] in
                self?.preferences.change { $0.guideSeen = true }
                self?.guideWindow?.contentViewController = nil
                self?.guideWindow = nil
                self?.guideWindowHandler = nil
            }
            window.delegate = handler
            guideWindowHandler = handler
            guideWindow = window
        }
        guideWindow?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate()
    }

    func closeEditor() {
        editor?.close()
    }

    /// One Settings window; a second call brings it to the front.
    func openSettings(at section: SettingsSection = .general) {
        if settingsWindow == nil {
            let window = NSWindow(contentViewController: NSHostingController(rootView: SettingsView(model: self, start: section)))
            window.title = strings["settings.title"]
            window.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
            window.toolbarStyle = .unified
            window.isReleasedWhenClosed = false
            window.setContentSize(NSSize(width: 820, height: 560))
            window.setFrameAutosaveName("DeckPultSettings")
            window.center()
            settingsWindow = window
        }
        settingsWindow?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate()
    }

    /// Installs DeckPult on a new board. Closing the window does not stop an installation; opening it shows it again.
    func openBoardSetup() {
        if boardWindow == nil {
            flasher.reset()
            let view = BoardSetupView(model: self) { [weak self] in self?.boardWindow?.close() }
            let window = NSWindow(contentViewController: NSHostingController(rootView: view))
            window.title = strings["board.title"]
            window.styleMask = [.titled, .closable]
            window.isReleasedWhenClosed = false
            window.center()
            let handler = WindowCloseHandler { [weak self] in
                self?.boardWindow?.contentViewController = nil
                self?.boardWindow = nil
                self?.boardWindowHandler = nil
            }
            window.delegate = handler
            boardWindowHandler = handler
            boardWindow = window
        }
        boardWindow?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate()
    }

    /// A tablet or phone as a deck. `existing`: the code of one that is known already.
    func openWebDeck(existing: String? = nil) {
        webDeckWindow?.close()
        let view = WebDeckView(model: self, existing: existing) { [weak self] in self?.webDeckWindow?.close() }
        let window = NSWindow(contentViewController: NSHostingController(rootView: view))
        window.title = strings["webdeck.title"]
        window.styleMask = [.titled, .closable]
        window.isReleasedWhenClosed = false
        window.center()
        // Closing drops the view and with it the code.
        let handler = WindowCloseHandler { [weak self] in
            self?.webDeckWindow?.contentViewController = nil
            self?.webDeckWindow = nil
            self?.closeHandlers["webdeck"] = nil
        }
        window.delegate = handler
        closeHandlers["webdeck"] = handler
        webDeckWindow = window
        window.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate()
    }

    func openWifiSetup(for deviceId: String) {
        if let window = wifiWindows[deviceId] {
            window.makeKeyAndOrderFront(nil)
        } else {
            let view = WifiSetupView(model: self, deviceId: deviceId) { [weak self] in self?.wifiWindows[deviceId]?.close() }
            let window = NSWindow(contentViewController: NSHostingController(rootView: view))
            window.title = strings["wifi.title", ["name": name(of: deviceId)]]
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

/// The menu bar icon, as chosen in Settings (`AppPreferences.MenuBarIcon`): filled while a deck is connected, and an
/// orange dot while a plugin waits on the user (a Claude Code tool call).
struct MenuBarIcon: View {
    let model: AppModel

    var body: some View {
        let mode = model.preferences.value.menuBarIcon
        // A hidden icon is there only while something waits: then it shows the dot.
        let request = !model.plugins.requests.waiting.isEmpty
        let refused = KeyPermission.shared.refused
        let waiting = mode != .connection && (request || refused)
        let connected = !model.links.registry.devices.isEmpty
        Image(nsImage: Self.image(waiting: waiting, connected: connected))
            .accessibilityLabel(model.strings[
                waiting ? (request ? "menu.icon.waiting" : "menu.icon.keys_refused") : connected ? "app.name" : "menu.icon.no_deck"])
    }

    /// Drawn by hand: a menu bar label shows only template images, and those have no color. A filled grid: a deck is
    /// connected.
    private static func image(waiting: Bool, connected: Bool) -> NSImage {
        let symbol = NSImage(systemSymbolName: connected ? "square.grid.3x2.fill" : "square.grid.3x2", accessibilityDescription: nil)!
            .withSymbolConfiguration(.init(pointSize: 14, weight: .regular))!
        guard waiting else {
            symbol.isTemplate = true
            return symbol
        }
        let size = NSSize(width: symbol.size.width + 4, height: symbol.size.height + 2)
        let image = NSImage(size: size, flipped: false) { _ in
            // Not a template, so the symbol takes the menu bar's text color itself.
            let tinted = symbol.copy() as! NSImage
            tinted.lockFocus()
            NSColor.labelColor.set()
            NSRect(origin: .zero, size: tinted.size).fill(using: .sourceAtop)
            tinted.unlockFocus()
            tinted.draw(at: NSPoint(x: 0, y: 1), from: .zero, operation: .sourceOver, fraction: 1)
            NSColor.systemOrange.setFill()
            NSBezierPath(ovalIn: NSRect(x: size.width - 7, y: size.height - 7, width: 7, height: 7)).fill()
            return true
        }
        image.isTemplate = false
        return image
    }
}
