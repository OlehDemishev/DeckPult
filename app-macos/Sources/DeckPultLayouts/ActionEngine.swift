import DeckPultLink
import DeckPultProtocol
import Foundation
import os

/// Errors returned when executing a host-side action.
public enum HostActionError: Error, Sendable, Equatable, CustomStringConvertible {
    case notConfigured
    case notApproved
    case invalidURL
    case executionFailed(String)

    public var description: String {
        switch self {
        case .notConfigured: "no host action configured"
        case .notApproved: "not approved on this computer"
        case .invalidURL: "invalid or unsafe URL"
        case .executionFailed(let msg): msg
        }
    }

    public var code: String {
        switch self {
        case .notConfigured: "not_configured"
        case .notApproved: "not_approved"
        case .invalidURL: "invalid_url"
        case .executionFailed: "execution_failed"
        }
    }
}

/// System-side execution hook (implemented with AppKit/Process in `DeckPultApp`, mocked in tests).
public protocol HostActionExecutor: Sendable {
    /// - Parameter approved: the user approved opening exactly this on this computer. Without it, only installed
    ///   applications open (`AppLocator`); any other throws `HostActionError.notApproved`.
    func openApp(_ app: String, approved: Bool) async throws
    /// Whether `openApp` would refuse this one without approval.
    func appNeedsApproval(_ app: String) async -> Bool
    func openURL(_ url: URL) async throws
    func runShell(_ command: String, workingDir: String?) async throws
    /// Presses a hotkey, types a text or presses a media key, for a deck that is no keyboard itself.
    func press(_ action: DPHidAction) async throws
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String
    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool)
    func toggleMute() async throws -> (percent: Int, muted: Bool)
    func readVolume() async -> (percent: Int, muted: Bool)?
    /// Every widget source except the volume and commands.
    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)?
}

public extension HostActionExecutor {
    func appNeedsApproval(_ app: String) async -> Bool { false }
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        try await runShell(command, workingDir: workingDir)
        return ""
    }
    func press(_ action: DPHidAction) async throws { throw HostActionError.executionFailed("this computer cannot press keys") }
    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool) { (50, false) }
    func toggleMute() async throws -> (percent: Int, muted: Bool) { (0, true) }
    func readVolume() async -> (percent: Int, muted: Bool)? { nil }
    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)? { nil }
}

/// No-op executor for headless or test contexts where only storage/bridge are used.
public struct NoopHostActionExecutor: HostActionExecutor {
    public init() {}
    public func openApp(_ app: String, approved: Bool) async throws {}
    public func openURL(_ url: URL) async throws {}
    public func runShell(_ command: String, workingDir: String?) async throws {}
}

/// Listens for `KeyEvent` messages from connected decks, runs the computer-side host actions stored in
/// `HostActionStore` (enforcing `CommandAllowlist` for shell commands, D-034), and switches pages automatically
/// when the frontmost application changes (D-050).
@MainActor
public final class ActionEngine {
    public let store: HostActionStore
    private let registry: DeviceRegistry
    private let executor: any HostActionExecutor
    /// What a volume tile shows while the sound is off, in the app's language.
    private let mutedText: String
    public var plugins: PluginHub? {
        didSet { plugins?.onHoldPage = { [weak self] in self?.holdPage($2, on: $1, for: $0) } }
    }
    /// Volume, lock and music for the strips beside the grid. Nil: decks show only what works without the computer.
    public var side: (any SideControls)? {
        didSet { side?.onChange = { [weak self] in self?.sendSideState() } }
    }
    /// Weather for the panel that a swipe down opens. Nil: the panel has nothing to show.
    public var weather: WeatherService? {
        didSet { weather?.onChange = { [weak self] in self?.sendWeather() } }
    }
    private var lastSideState: SideState?
    private var configs: [String: HostActionsConfig] = [:]
    private var allowlist = CommandAllowlist()
    private var lastAutoSwitchedPage: [String: String] = [:]
    /// The page each deck shows, as far as this computer knows: swipes and folders are not reported.
    private var lastKnownPage: [String: String] = [:]
    /// Pages that plugins keep open while they wait for the user, by deck.
    private var heldPages: [String: (connection: UUID, pageId: String)] = [:]
    private var toggleStates: [String: Bool] = [:]
    /// Toggles that press keys and are on, on decks that are no keyboards ("deck/page/key").
    private var keyToggles: Set<String> = []
    /// Keys are pressed one tile after the other, whatever delays they have.
    private var typing: Task<Void, Never>?
    private var lastWidgetValues: [String: (text: String, progress: Float?)] = [:]
    private var lastWidgetPollAt: [String: Date] = [:]
    /// Widgets whose value is being read. None is read twice at the same time.
    private var widgetsInFlight: Set<String> = []
    private var messageTask: Task<Void, Never>?
    private var widgetTask: Task<Void, Never>?
    private var started = false
    private let delaySleep: @Sendable (UInt32) async -> Void

    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")
    /// `TileUpdate.value_text` has 32 bytes on the deck, with the closing zero.
    private static let maxValueTextBytes = 31

    public init(
        store: HostActionStore,
        registry: DeviceRegistry,
        executor: any HostActionExecutor,
        mutedText: String = "Muted",
        delaySleep: @escaping @Sendable (UInt32) async -> Void = { ms in
            try? await Task.sleep(nanoseconds: UInt64(ms) * 1_000_000)
        }
    ) {
        self.store = store
        self.registry = registry
        self.executor = executor
        self.mutedText = mutedText
        self.delaySleep = delaySleep
        self.configs = store.loadAllConfigs()
        self.allowlist = store.loadAllowlist()
    }

    public func start() {
        guard !started else { return }
        started = true
        configs = store.loadAllConfigs()
        allowlist = store.loadAllowlist()
        let stream = registry.events()
        messageTask = Task { [weak self] in
            for await event in stream {
                guard let self else { return }
                switch event {
                case .message(let message):
                    self.handle(message)
                case .linkDown(let deviceId, _) where !self.registry.devices.contains { $0.id == deviceId }:
                    self.notifyPluginTilesDisappear(for: deviceId)
                case .linkUp, .linkDown:
                    break
                }
            }
        }
        widgetTask = Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                // Not awaited: one slow widget must not hold up the others' next round.
                Task { await self.pollWidgets() }
                try? await Task.sleep(for: .seconds(2))
            }
        }
    }

    public func stop() {
        messageTask?.cancel()
        messageTask = nil
        widgetTask?.cancel()
        widgetTask = nil
        started = false
    }

    // MARK: - Config & Allowlist

    public func config(for deviceId: String) -> HostActionsConfig {
        configs[deviceId] ?? HostActionsConfig()
    }

    public func saveConfig(_ config: HostActionsConfig, for deviceId: String) throws(DocumentStore.StoreError) -> HostActionsConfig {
        try store.saveConfig(config, for: deviceId)
        notifyPluginTilesDisappear(for: deviceId, except: config)
        configs[deviceId] = config
        lastAutoSwitchedPage.removeValue(forKey: deviceId)
        lastWidgetValues = lastWidgetValues.filter { !$0.key.hasPrefix("\(deviceId)/") }
        lastWidgetPollAt = lastWidgetPollAt.filter { !$0.key.hasPrefix("\(deviceId)/") }
        if started {
            Task { [weak self] in await self?.pollWidgets(force: true) }
            notifyPluginTilesAppear(for: deviceId)
        }
        return config
    }

    public func notifyAllPluginTilesAppear() {
        for device in registry.devices where !device.firmwareMismatch {
            notifyPluginTilesAppear(for: device.id)
        }
    }

    public func notifyPluginTilesAppear(for deviceId: String) {
        guard let plugins, registry.devices.contains(where: { $0.id == deviceId && !$0.firmwareMismatch }) else { return }
        for tile in pluginTiles(of: deviceId) {
            plugins.dispatchKey(eventName: "willAppear", deviceId: deviceId, pageId: tile.pageId, keyId: tile.keyId,
                                pluginId: tile.pluginId, actionId: tile.actionId, params: tile.params)
        }
    }

    /// Tells plugins about tiles that are gone: the deck left, or `next` binds them to something else.
    private func notifyPluginTilesDisappear(for deviceId: String, except next: HostActionsConfig? = nil) {
        guard let plugins else { return }
        for tile in pluginTiles(of: deviceId) where next?.bindings[tile.bindingKey] != configs[deviceId]?.bindings[tile.bindingKey] {
            plugins.dispatchKey(eventName: "willDisappear", deviceId: deviceId, pageId: tile.pageId, keyId: tile.keyId,
                                pluginId: tile.pluginId, actionId: tile.actionId, params: tile.params)
        }
    }

    private struct PluginTile {
        var bindingKey, pageId, keyId, pluginId, actionId: String
        var params: [String: JSONValue]
    }

    private func pluginTiles(of deviceId: String) -> [PluginTile] {
        (configs[deviceId]?.bindings ?? [:]).compactMap { key, action in
            guard case .plugin(let pluginId, let actionId, let params) = action else { return nil }
            let parts = key.split(separator: "/", maxSplits: 1)
            guard parts.count == 2 else { return nil }
            return PluginTile(bindingKey: key, pageId: String(parts[0]), keyId: String(parts[1]), pluginId: pluginId,
                              actionId: actionId, params: params)
        }
    }

    /// Pages about Claude: those with its Confirm key, and those a per-app rule opens for Claude's app.
    public func claudePages(of deviceId: String) -> [String] {
        let confirm = pluginTiles(of: deviceId).filter { $0.pluginId == "claude-code" && $0.actionId == "confirm" }.map(\.pageId)
        let byRule = config(for: deviceId).appRules.filter { $0.enabled && [DeckQuestions.claudeBundleId, "Claude"].contains($0.app) }.map(\.pageId)
        return Set(confirm + byRule).sorted()
    }

    public func forgetDevice(_ deviceId: String) throws(DocumentStore.StoreError) {
        try store.deleteConfig(for: deviceId)
        notifyPluginTilesDisappear(for: deviceId)
        configs.removeValue(forKey: deviceId)
        lastAutoSwitchedPage.removeValue(forKey: deviceId)
        lastKnownPage.removeValue(forKey: deviceId)
        heldPages.removeValue(forKey: deviceId)
    }

    public var approvedHashes: [String] {
        allowlist.hashes.sorted()
    }

    public func approveCommand(_ command: String, workingDir: String = "") throws(DocumentStore.StoreError) -> String {
        var next = allowlist
        let hash = next.approve(command: command, workingDir: workingDir)
        try store.saveAllowlist(next)
        allowlist = next
        return hash
    }

    public func revokeHash(_ hash: String) throws(DocumentStore.StoreError) {
        var next = allowlist
        next.revoke(hash: hash)
        try store.saveAllowlist(next)
        allowlist = next
    }

    /// For the editor: whether an application needs approval to open, and has it.
    public func appApproval(_ app: String) async -> (needed: Bool, approved: Bool) {
        (await executor.appNeedsApproval(app), allowlist.isApproved(app: app))
    }

    public func setApproved(_ approved: Bool, app: String) throws(DocumentStore.StoreError) {
        var next = allowlist
        next.setApproved(approved, app: app)
        try store.saveAllowlist(next)
        allowlist = next
    }

    // MARK: - KeyEvent, EncoderEvent & Active-App Dispatch

    private func handle(_ msg: ReceivedMessage) {
        switch msg.envelope.body {
        case .keyEvent(let event):
            // Fire once on DOWN (the firmware sends DOWN+UP on tap release and DOWN+LONG+UP on long press). Plugins get all three.
            guard event.press == .down else {
                forwardToPlugin(event, from: msg.deviceId)
                return
            }
            let deviceId = msg.deviceId
            let pageId = event.pageID
            let keyId = event.keyID
            if pageId != SideStrips.pageId, pageId != heldPages[deviceId]?.pageId { lastKnownPage[deviceId] = pageId }
            if pageId == SideStrips.pageId {
                if keyId == "lock" {
                    runSide { try $0.lockScreen() }
                } else if let key = SideMediaKey(rawValue: keyId) {
                    runSide { try $0.press(key) }
                }
                return
            }
            if pressKeys(deviceId: deviceId, pageId: pageId, keyId: keyId) { return }
            Task { [weak self] in
                guard let self else { return }
                do {
                    try await self.runBinding(deviceId: deviceId, pageId: pageId, keyId: keyId)
                } catch HostActionError.notConfigured {
                    Self.log.debug("no host action for \(deviceId, privacy: .public) \(pageId, privacy: .public)/\(keyId, privacy: .public)")
                } catch {
                    Self.log.error("host action failed for \(pageId, privacy: .public)/\(keyId, privacy: .public): \(String(describing: error), privacy: .public)")
                }
            }

        case .encoderEvent(let event):
            let deviceId = msg.deviceId
            let pageId = event.pageID
            let keyId = event.encoderID
            let delta = Int(event.delta)
            let pressed = event.pressed
            if pageId == SideStrips.pageId {
                if keyId == "volume" { runSide { pressed ? try $0.toggleMute() : try $0.changeVolume(byPercent: delta) } }
                return
            }
            Task { [weak self] in
                guard let self else { return }
                do {
                    try await self.handleEncoder(deviceId: deviceId, pageId: pageId, keyId: keyId, delta: delta, pressed: pressed)
                } catch HostActionError.notConfigured {
                    Self.log.debug("no encoder action for \(deviceId, privacy: .public) \(pageId, privacy: .public)/\(keyId, privacy: .public)")
                } catch {
                    Self.log.error("encoder action failed for \(pageId, privacy: .public)/\(keyId, privacy: .public): \(String(describing: error), privacy: .public)")
                }
            }

        case .layoutState:
            // Fresh layout active on deck: push current widget values and wake plugin tiles right away.
            let deviceId = msg.deviceId
            lastWidgetValues = lastWidgetValues.filter { !$0.key.hasPrefix("\(deviceId)/") }
            keyToggles = keyToggles.filter { !$0.hasPrefix("\(deviceId)/") }
            Task { [weak self] in await self?.pollWidgets(force: true) }
            notifyPluginTilesAppear(for: deviceId)
            if let side { sendSideState(side.state, to: deviceId) }
            sendWeather(to: deviceId)

        default:
            break
        }
    }

    // MARK: - Keys for decks that are no keyboards (D-090)

    /// Swipes that press keys arrive under these names.
    private static let swipeKeys: [String: DPSwipeDirection] = [
        "swipe_left": .left, "swipe_right": .right, "swipe_up": .up, "swipe_down": .down,
    ]

    /// Runs the keys of a tile or swipe of a deck without USB and Bluetooth, as such a deck cannot. They come from the
    /// pages this computer sent to it: the deck names only the tile. False if this press is something else.
    private func pressKeys(deviceId: String, pageId: String, keyId: String) -> Bool {
        guard let capabilities = registry.devices.first(where: { $0.id == deviceId })?.hello.capabilities,
              !capabilities.usbHid, !capabilities.ble,
              let page = registry.sentPages[deviceId]?.first(where: { $0.pageID == pageId })
        else { return false }
        if let tile = page.tiles.first(where: { $0.keyID == keyId }) {
            switch tile.kind {
            case .hid:
                type(tile.hidActions, delays: tile.delaysMs)
            case .toggle where !tile.hidActions.isEmpty || !tile.toggleOn.hidActions.isEmpty:
                let key = "\(deviceId)/\(pageId)/\(keyId)"
                let on = keyToggles.insert(key).inserted
                if !on { keyToggles.remove(key) }
                type(on ? tile.hidActions : tile.toggleOn.hidActions, delays: on ? tile.delaysMs : tile.toggleOn.delaysMs)
                sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, toggleState: on)
            default:
                return false
            }
            return true
        }
        guard let direction = Self.swipeKeys[keyId],
              let swipe = page.swipes.first(where: { $0.direction == direction && $0.action == .hid })
        else { return false }
        type(swipe.hidActions, delays: swipe.delaysMs)
        return true
    }

    private func type(_ actions: [DPHidAction], delays: [UInt32]) {
        let before = typing
        typing = Task { [executor, delaySleep] in
            await before?.value
            for (index, action) in actions.enumerated() {
                do {
                    try await executor.press(action)
                } catch {
                    // Never what it was: it can be a password.
                    Self.log.error("cannot press a key: \(String(describing: error), privacy: .public)")
                    return
                }
                if index < delays.count, delays[index] > 0 { await delaySleep(delays[index]) }
            }
        }
    }

    private func forwardToPlugin(_ event: DPKeyEvent, from deviceId: String) {
        let name: String
        switch event.press {
        case .long: name = "keyLong"
        case .up: name = "keyUp"
        default: return
        }
        // In a task like the press itself, so that it arrives after it.
        Task { [weak self] in
            guard let self,
                  case .plugin(let pluginId, let actionId, let params)? =
                    configs[deviceId]?.bindings[HostActionsConfig.bindingKey(pageId: event.pageID, keyId: event.keyID)]
            else { return }
            plugins?.dispatchKey(eventName: name, deviceId: deviceId, pageId: event.pageID, keyId: event.keyID,
                                 pluginId: pluginId, actionId: actionId, params: params)
        }
    }

    // MARK: - Side strips (D-051)

    private func runSide(_ action: (any SideControls) throws -> Void) {
        guard let side else { return }
        do {
            try action(side)
        } catch {
            Self.log.error("side control failed: \(String(describing: error), privacy: .public)")
            sendSideState(force: true)  // the deck already shows the level it asked for
        }
    }

    private func sendSideState(force: Bool = false) {
        guard started, let state = side?.state, force || state != lastSideState else { return }
        lastSideState = state
        for device in registry.devices where !device.firmwareMismatch { sendSideState(state, to: device.id) }
    }

    /// A deck with an older firmware answers `unknownPage` and goes on without strips.
    private func sendSideState(_ state: SideState, to deviceId: String) {
        for update in SideStrips.updates(for: state) {
            do {
                try registry.send(.tileUpdate(update), to: deviceId)
            } catch {
                Self.log.debug("cannot send the side state to \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
            }
        }
    }

    // MARK: - Weather panel (D-052)

    /// To one deck, or to all. A deck with an older firmware answers `unknownPage` and goes on without the panel.
    private func sendWeather(to deviceId: String? = nil) {
        guard started, let weather else { return }
        let updates = WeatherService.updates(for: weather.report)
        for device in registry.devices where !device.firmwareMismatch && (deviceId == nil || device.id == deviceId) {
            do {
                for update in updates { try registry.send(.tileUpdate(update), to: device.id) }
            } catch {
                Self.log.debug("cannot send the weather to \(device.id, privacy: .public): \(String(describing: error), privacy: .public)")
            }
        }
    }

    /// Handles a virtual encoder turn or tap for `(deviceId, pageId, keyId)`.
    public func handleEncoder(deviceId: String, pageId: String, keyId: String, delta: Int, pressed: Bool, layer: Int = 0) async throws(HostActionError) {
        let key = HostActionsConfig.bindingKey(pageId: pageId, keyId: keyId)
        guard let action = configs[deviceId]?.bindings[key] else { throw .notConfigured }
        if case .plugin(let pluginId, let actionId, let params) = action {
            plugins?.dispatchEncoder(deviceId: deviceId, pageId: pageId, keyId: keyId, pluginId: pluginId,
                                     actionId: actionId, delta: delta, layer: layer, pressed: pressed, params: params)
            return
        }
        guard case .encoder(let mode, let cwCmd, let ccwCmd, let pressCmd, let wd) = action else {
            throw .notConfigured
        }
        if mode == "volume" {
            let state: (percent: Int, muted: Bool)
            do {
                state = pressed ? try await executor.toggleMute() : try await executor.adjustVolume(deltaSteps: delta)
            } catch {
                throw .executionFailed(String(describing: error))
            }
            let reading = volumeReading(state)
            sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: reading.text, progress: reading.progress)
        } else if mode == "shell" {
            let cmd = pressed ? pressCmd : (delta > 0 ? cwCmd : (delta < 0 ? ccwCmd : ""))
            guard !cmd.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
            guard allowlist.isApproved(command: cmd, workingDir: wd) else { throw .notApproved }
            let repeats = pressed ? 1 : min(abs(delta), 8)
            for _ in 0..<repeats {
                do {
                    try await executor.runShell(cmd, workingDir: wd.isEmpty ? nil : wd)
                } catch {
                    throw .executionFailed(String(describing: error))
                }
            }
        }
    }

    /// Runs the configured host action for `(deviceId, pageId, keyId)`. Used both by live `KeyEvent`s and `actions.test`.
    public func runBinding(deviceId: String, pageId: String, keyId: String) async throws(HostActionError) {
        let key = HostActionsConfig.bindingKey(pageId: pageId, keyId: keyId)
        guard let action = configs[deviceId]?.bindings[key] else {
            throw .notConfigured
        }
        switch action {
        case .toggle(let onSteps, let offSteps):
            let stateKey = "\(deviceId)/\(key)"
            let nextOn = !(toggleStates[stateKey] ?? false)
            try await runSteps(nextOn ? onSteps : offSteps, for: deviceId)
            toggleStates[stateKey] = nextOn
            sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, toggleState: nextOn)
        case .widget(let source, _, let cmd, let wd):
            if source == "volume" {
                do {
                    let reading = volumeReading(try await executor.toggleMute())
                    sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: reading.text, progress: reading.progress)
                } catch {
                    throw .executionFailed(String(describing: error))
                }
            } else {
                await refreshWidget(deviceId: deviceId, pageId: pageId, keyId: keyId, source: source, command: cmd, workingDir: wd, force: true)
            }
        case .encoder:
            try await handleEncoder(deviceId: deviceId, pageId: pageId, keyId: keyId, delta: 0, pressed: true)
        case .plugin(let pluginId, let actionId, let params):
            plugins?.dispatchKey(eventName: "keyDown", deviceId: deviceId, pageId: pageId, keyId: keyId,
                                 pluginId: pluginId, actionId: actionId, params: params)
        default:
            try await execute(action, for: deviceId)
        }
    }

    public func execute(_ action: HostAction, for deviceId: String) async throws(HostActionError) {
        switch action {
        case .openApp(let app, let switchPageId):
            try await openApp(app, for: deviceId)
            if !switchPageId.isEmpty {
                switchDeckPage(deviceId: deviceId, pageId: switchPageId)
            }

        case .openUrl(let rawURL, let switchPageId):
            guard HostStep.isSafeURLString(rawURL),
                  let url = URL(string: rawURL.trimmingCharacters(in: .whitespacesAndNewlines))
            else { throw .invalidURL }
            do {
                try await executor.openURL(url)
            } catch {
                throw .executionFailed(String(describing: error))
            }
            if !switchPageId.isEmpty {
                switchDeckPage(deviceId: deviceId, pageId: switchPageId)
            }

        case .shell(let command, let workingDir, let switchPageId):
            guard allowlist.isApproved(command: command, workingDir: workingDir) else {
                Self.log.warning("refused unapproved shell command on \(deviceId, privacy: .public)")
                throw .notApproved
            }
            do {
                try await executor.runShell(command, workingDir: workingDir.isEmpty ? nil : workingDir)
            } catch {
                throw .executionFailed(String(describing: error))
            }
            if !switchPageId.isEmpty {
                switchDeckPage(deviceId: deviceId, pageId: switchPageId)
            }

        case .switchPage(let pageId):
            switchDeckPage(deviceId: deviceId, pageId: pageId)

        case .multi(let steps):
            try await runSteps(steps, for: deviceId)

        case .toggle(let onSteps, _):
            try await runSteps(onSteps, for: deviceId)

        case .widget, .encoder, .plugin:
            break
        }
    }

    private func openApp(_ app: String, for deviceId: String) async throws(HostActionError) {
        do {
            try await executor.openApp(app, approved: allowlist.isApproved(app: app))
        } catch HostActionError.notApproved {
            Self.log.warning("refused to open an unapproved application on \(deviceId, privacy: .public)")
            throw .notApproved
        } catch {
            throw .executionFailed(String(describing: error))
        }
    }

    private func runSteps(_ steps: [HostStep], for deviceId: String) async throws(HostActionError) {
        for step in steps {
            switch step {
            case .openApp(let app):
                try await openApp(app, for: deviceId)
            case .openUrl(let rawURL):
                guard HostStep.isSafeURLString(rawURL),
                      let url = URL(string: rawURL.trimmingCharacters(in: .whitespacesAndNewlines))
                else { throw .invalidURL }
                do { try await executor.openURL(url) } catch { throw .executionFailed(String(describing: error)) }
            case .shell(let command, let workingDir):
                guard allowlist.isApproved(command: command, workingDir: workingDir) else {
                    Self.log.warning("refused unapproved shell step on \(deviceId, privacy: .public)")
                    throw .notApproved
                }
                do {
                    try await executor.runShell(command, workingDir: workingDir.isEmpty ? nil : workingDir)
                } catch {
                    throw .executionFailed(String(describing: error))
                }
            case .switchPage(let pageId):
                switchDeckPage(deviceId: deviceId, pageId: pageId)
            case .delay(let ms):
                await delaySleep(ms)
            }
        }
    }

    /// Polls configured live widget tiles on connected decks and sends `TileUpdate` whenever their value changes. All due
    /// widgets are read side by side; returns when the last one is done.
    public func pollWidgets(force: Bool = false) async {
        let now = Date()
        var due: [Task<Void, Never>] = []
        for device in registry.devices where !device.firmwareMismatch {
            let deviceId = device.id
            guard let cfg = configs[deviceId] else { continue }
            for (bindingKey, action) in cfg.bindings {
                guard case .widget(let source, let intervalSec, let cmd, let wd) = action else { continue }
                let parts = bindingKey.split(separator: "/", maxSplits: 1)
                guard parts.count == 2 else { continue }
                let cacheKey = "\(deviceId)/\(bindingKey)"
                if !force, let last = lastWidgetPollAt[cacheKey], now.timeIntervalSince(last) < Double(intervalSec) {
                    continue
                }
                lastWidgetPollAt[cacheKey] = now
                due.append(Task {
                    await refreshWidget(deviceId: deviceId, pageId: String(parts[0]), keyId: String(parts[1]),
                                        source: source, command: cmd, workingDir: wd, force: force)
                })
            }
        }
        for task in due { await task.value }
    }

    private func refreshWidget(deviceId: String, pageId: String, keyId: String, source: String,
                               command: String, workingDir: String, force: Bool) async {
        let cacheKey = "\(deviceId)/\(pageId)/\(keyId)"
        guard widgetsInFlight.insert(cacheKey).inserted else { return }
        defer { widgetsInFlight.remove(cacheKey) }
        var reading: (text: String, progress: Float?)?
        if source == "shell" {
            if !command.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
               allowlist.isApproved(command: command, workingDir: workingDir),
               let output = try? await executor.runShellOutput(command, workingDir: workingDir.isEmpty ? nil : workingDir) {
                let firstLine = output.split(whereSeparator: \.isNewline).first.map(String.init)?
                    .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                reading = (firstLine.prefix(utf8Bytes: Self.maxValueTextBytes), nil)
            }
        } else if source == "volume" {
            reading = await executor.readVolume().map(volumeReading)
        } else {
            reading = await executor.readSystemMetric(source)
        }
        guard let reading else { return }
        if !force, let prev = lastWidgetValues[cacheKey], prev.text == reading.text && prev.progress == reading.progress {
            return
        }
        lastWidgetValues[cacheKey] = reading
        sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: reading.text, progress: reading.progress)
    }

    private func volumeReading(_ volume: (percent: Int, muted: Bool)) -> (text: String, progress: Float?) {
        let percent = max(0, min(100, volume.percent))
        return volume.muted ? (mutedText, 0) : ("\(percent)%", Float(percent) / 100)
    }

    private func sendTileUpdate(deviceId: String, pageId: String, keyId: String,
                                valueText: String? = nil, progress: Float? = nil, toggleState: Bool? = nil) {
        let msg = DPTileUpdate.with {
            $0.pageID = pageId
            $0.keyID = keyId
            if let valueText { $0.valueText = valueText.prefix(utf8Bytes: Self.maxValueTextBytes) }
            if let progress { $0.progress = max(0, min(1, progress)) }
            if let toggleState { $0.toggleState = toggleState }
        }
        do {
            try registry.send(.tileUpdate(msg), to: deviceId)
        } catch {
            Self.log.debug("cannot send TileUpdate to \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }

    /// Evaluates per-app auto-switch rules across every connected deck when the frontmost application changes.
    public func handleActiveAppChanged(bundleId: String?, appName: String?) {
        for device in registry.devices where !device.firmwareMismatch {
            let deviceId = device.id
            guard let cfg = configs[deviceId], cfg.autoSwitchEnabled else { continue }
            guard let matched = cfg.appRules.first(where: { $0.matches(bundleId: bundleId, appName: appName) }) else {
                lastAutoSwitchedPage.removeValue(forKey: deviceId)
                continue
            }
            if lastAutoSwitchedPage[deviceId] == matched.pageId { continue }
            lastAutoSwitchedPage[deviceId] = matched.pageId
            switchDeckPage(deviceId: deviceId, pageId: matched.pageId)
        }
    }

    /// Shows a page on the deck, as a key with "go to page" would. The deck does not report its page back.
    public func showPage(_ pageId: String, on deviceId: String) {
        switchDeckPage(deviceId: deviceId, pageId: pageId)
    }

    /// Opens a plugin's page and keeps app rules from switching away. Afterwards the deck goes back to the page known last;
    /// without one it stays.
    private func holdPage(_ pageId: String?, on deviceId: String?, for connection: UUID) {
        guard let deviceId else {
            for (deck, held) in heldPages where held.connection == connection { holdPage(nil, on: deck, for: connection) }
            return
        }
        if let pageId {
            guard heldPages[deviceId]?.pageId != pageId else { return }
            heldPages[deviceId] = (connection, pageId)
            sendActivePage(pageId, to: deviceId)
        } else if let held = heldPages[deviceId], held.connection == connection {
            heldPages[deviceId] = nil
            if let back = lastKnownPage[deviceId], back != held.pageId { sendActivePage(back, to: deviceId) }
        }
    }

    private func switchDeckPage(deviceId: String, pageId: String) {
        lastKnownPage[deviceId] = pageId
        // Opened once the plugin lets go.
        if heldPages[deviceId] != nil { return }
        sendActivePage(pageId, to: deviceId)
    }

    private func sendActivePage(_ pageId: String, to deviceId: String) {
        let msg = DPActivePage.with { $0.pageID = pageId }
        do {
            try registry.send(.activePage(msg), to: deviceId)
        } catch {
            Self.log.debug("cannot switch page on \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }
}
