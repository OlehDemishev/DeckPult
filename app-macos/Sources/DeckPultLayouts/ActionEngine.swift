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
        case .notApproved: "shell command is not approved on this computer"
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
    func openApp(_ app: String) async throws
    func openURL(_ url: URL) async throws
    func runShell(_ command: String, workingDir: String?) async throws
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String
    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool)
    func toggleMute() async throws -> (percent: Int, muted: Bool)
    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)?
}

public extension HostActionExecutor {
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        try await runShell(command, workingDir: workingDir)
        return ""
    }
    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool) { (50, false) }
    func toggleMute() async throws -> (percent: Int, muted: Bool) { (0, true) }
    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)? { nil }
}

/// No-op executor for headless or test contexts where only storage/bridge are used.
public struct NoopHostActionExecutor: HostActionExecutor {
    public init() {}
    public func openApp(_ app: String) async throws {}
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
    public var plugins: PluginHub?
    private var configs: [String: HostActionsConfig] = [:]
    private var allowlist = CommandAllowlist()
    private var lastAutoSwitchedPage: [String: String] = [:]
    private var toggleStates: [String: Bool] = [:]
    private var lastWidgetValues: [String: (text: String, progress: Float?)] = [:]
    private var lastWidgetPollAt: [String: Date] = [:]
    private var messageTask: Task<Void, Never>?
    private var widgetTask: Task<Void, Never>?
    private var started = false
    private let delaySleep: @Sendable (UInt32) async -> Void

    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")

    public init(
        store: HostActionStore,
        registry: DeviceRegistry,
        executor: any HostActionExecutor,
        delaySleep: @escaping @Sendable (UInt32) async -> Void = { ms in
            try? await Task.sleep(nanoseconds: UInt64(ms) * 1_000_000)
        }
    ) {
        self.store = store
        self.registry = registry
        self.executor = executor
        self.delaySleep = delaySleep
        self.configs = store.loadAllConfigs()
        self.allowlist = store.loadAllowlist()
    }

    public func start() {
        guard !started else { return }
        started = true
        configs = store.loadAllConfigs()
        allowlist = store.loadAllowlist()
        let stream = registry.messages()
        messageTask = Task { [weak self] in
            for await msg in stream {
                guard let self else { return }
                self.handle(msg)
            }
        }
        widgetTask = Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                await self.pollWidgets()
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
        guard let plugins, let cfg = configs[deviceId] else { return }
        for (bindingKey, action) in cfg.bindings {
            guard case .plugin(let pluginId, let actionId, let params) = action else { continue }
            let parts = bindingKey.split(separator: "/", maxSplits: 1)
            guard parts.count == 2 else { continue }
            plugins.dispatchKey(eventName: "willAppear", deviceId: deviceId, pageId: String(parts[0]),
                                keyId: String(parts[1]), pluginId: pluginId, actionId: actionId, params: params)
        }
    }

    public func forgetDevice(_ deviceId: String) throws(DocumentStore.StoreError) {
        try store.deleteConfig(for: deviceId)
        configs.removeValue(forKey: deviceId)
        lastAutoSwitchedPage.removeValue(forKey: deviceId)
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

    // MARK: - KeyEvent, EncoderEvent & Active-App Dispatch

    private func handle(_ msg: ReceivedMessage) {
        switch msg.envelope.body {
        case .keyEvent(let event):
            // Fire once on DOWN (the firmware sends DOWN+UP on tap release and DOWN+LONG+UP on long press).
            guard event.press == .down else { return }
            let deviceId = msg.deviceId
            let pageId = event.pageID
            let keyId = event.keyID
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
            Task { [weak self] in await self?.pollWidgets(force: true) }
            notifyPluginTilesAppear(for: deviceId)

        default:
            break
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
            let text = state.muted ? "Muted" : "\(state.percent)%"
            let prog = state.muted ? Float(0) : Float(max(0, min(100, state.percent))) / 100.0
            sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: text, progress: prog)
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
                    let state = try await executor.toggleMute()
                    let text = state.muted ? "Muted" : "\(state.percent)%"
                    let prog = state.muted ? Float(0) : Float(max(0, min(100, state.percent))) / 100.0
                    sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: text, progress: prog)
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
            do {
                try await executor.openApp(app)
            } catch {
                throw .executionFailed(String(describing: error))
            }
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

    private func runSteps(_ steps: [HostStep], for deviceId: String) async throws(HostActionError) {
        for step in steps {
            switch step {
            case .openApp(let app):
                do { try await executor.openApp(app) } catch { throw .executionFailed(String(describing: error)) }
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

    /// Polls configured live widget tiles on connected decks and sends `TileUpdate` whenever their value changes.
    public func pollWidgets(force: Bool = false) async {
        let now = Date()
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
                await refreshWidget(deviceId: deviceId, pageId: String(parts[0]), keyId: String(parts[1]),
                                    source: source, command: cmd, workingDir: wd, force: force)
            }
        }
    }

    private func refreshWidget(deviceId: String, pageId: String, keyId: String, source: String,
                               command: String, workingDir: String, force: Bool) async {
        var reading: (text: String, progress: Float?)?
        if source == "shell" {
            if !command.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
               allowlist.isApproved(command: command, workingDir: workingDir),
               let output = try? await executor.runShellOutput(command, workingDir: workingDir.isEmpty ? nil : workingDir) {
                let firstLine = output.split(whereSeparator: \.isNewline).first.map(String.init)?
                    .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                reading = (String(firstLine.prefix(31)), nil)
            }
        } else {
            reading = await executor.readSystemMetric(source)
        }
        guard let reading else { return }
        let cacheKey = "\(deviceId)/\(pageId)/\(keyId)"
        if !force, let prev = lastWidgetValues[cacheKey], prev.text == reading.text && prev.progress == reading.progress {
            return
        }
        lastWidgetValues[cacheKey] = reading
        sendTileUpdate(deviceId: deviceId, pageId: pageId, keyId: keyId, valueText: reading.text, progress: reading.progress)
    }

    private func sendTileUpdate(deviceId: String, pageId: String, keyId: String,
                                valueText: String? = nil, progress: Float? = nil, toggleState: Bool? = nil) {
        let msg = DPTileUpdate.with {
            $0.pageID = pageId
            $0.keyID = keyId
            if let valueText { $0.valueText = String(valueText.prefix(31)) }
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

    private func switchDeckPage(deviceId: String, pageId: String) {
        let msg = DPActivePage.with { $0.pageID = pageId }
        do {
            try registry.send(.activePage(msg), to: deviceId)
        } catch {
            Self.log.debug("cannot switch page on \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }
}
