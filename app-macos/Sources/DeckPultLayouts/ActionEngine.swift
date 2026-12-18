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
    private var configs: [String: HostActionsConfig] = [:]
    private var allowlist = CommandAllowlist()
    private var lastAutoSwitchedPage: [String: String] = [:]
    private var messageTask: Task<Void, Never>?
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
    }

    public func stop() {
        messageTask?.cancel()
        messageTask = nil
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
        return config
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

    // MARK: - KeyEvent & Active-App Dispatch

    private func handle(_ msg: ReceivedMessage) {
        guard case .keyEvent(let event) = msg.envelope.body else { return }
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
    }

    /// Runs the configured host action for `(deviceId, pageId, keyId)`. Used both by live `KeyEvent`s and `actions.test`.
    public func runBinding(deviceId: String, pageId: String, keyId: String) async throws(HostActionError) {
        let key = HostActionsConfig.bindingKey(pageId: pageId, keyId: keyId)
        guard let action = configs[deviceId]?.bindings[key] else {
            throw .notConfigured
        }
        try await execute(action, for: deviceId)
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
                        Self.log.warning("refused unapproved shell step in multi-action on \(deviceId, privacy: .public)")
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
