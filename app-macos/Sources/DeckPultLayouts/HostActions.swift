import CryptoKit
import DeckPultLink
import Foundation
import os

/// One step inside a host-side multi-action sequence (D-050). Stored on the computer only (D-030), never on the deck.
public enum HostStep: Sendable, Equatable {
    case openApp(app: String)
    case openUrl(url: String)
    case shell(command: String, workingDir: String)
    case switchPage(pageId: String)
    case delay(ms: UInt32)

    public static let maxDelayMs: UInt32 = 30_000
    public static let maxCommandBytes = 4096
    public static let maxFieldBytes = 1024

    public func json() -> JSONValue {
        switch self {
        case .openApp(let app):
            return ["type": .string("openApp"), "app": .string(app)]
        case .openUrl(let url):
            return ["type": .string("openUrl"), "url": .string(url)]
        case .shell(let command, let workingDir):
            var obj: [String: JSONValue] = ["type": .string("shell"), "command": .string(command)]
            if !workingDir.isEmpty { obj["workingDir"] = .string(workingDir) }
            return .object(obj)
        case .switchPage(let pageId):
            return ["type": .string("switchPage"), "pageId": .string(pageId)]
        case .delay(let ms):
            return ["type": .string("delay"), "ms": .number(Double(ms))]
        }
    }

    public init(json: JSONValue) throws(LayoutError) {
        guard let obj = json.objectValue else { throw LayoutError("step is not an object") }
        guard let type = obj["type"]?.stringValue else { throw LayoutError("step type missing") }
        switch type {
        case "openApp":
            guard let app = obj["app"]?.stringValue, !app.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  app.utf8.count <= Self.maxFieldBytes
            else { throw LayoutError("step openApp: bad app") }
            self = .openApp(app: app)
        case "openUrl":
            guard let url = obj["url"]?.stringValue, Self.isSafeURLString(url), url.utf8.count <= Self.maxFieldBytes
            else { throw LayoutError("step openUrl: bad url") }
            self = .openUrl(url: url)
        case "shell":
            guard let cmd = obj["command"]?.stringValue, !cmd.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  cmd.utf8.count <= Self.maxCommandBytes
            else { throw LayoutError("step shell: bad command") }
            let wd: String
            switch obj["workingDir"] {
            case nil, .null: wd = ""
            case .string(let s):
                guard s.utf8.count <= Self.maxFieldBytes else { throw LayoutError("step shell: workingDir too long") }
                wd = s
            default: throw LayoutError("step shell: workingDir is not a string")
            }
            self = .shell(command: cmd, workingDir: wd)
        case "switchPage":
            guard let pageId = obj["pageId"]?.stringValue, LayoutDocument.isValidId(pageId)
            else { throw LayoutError("step switchPage: bad pageId") }
            self = .switchPage(pageId: pageId)
        case "delay":
            guard let ms = obj["ms"]?.integer(UInt32.self), ms >= 10, ms <= Self.maxDelayMs
            else { throw LayoutError("step delay: ms out of range") }
            self = .delay(ms: ms)
        default:
            throw LayoutError("unknown step type \(type.prefix(32))")
        }
    }

    public static func isSafeURLString(_ raw: String) -> Bool {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, let url = URL(string: trimmed), let scheme = url.scheme?.lowercased(), !scheme.isEmpty
        else { return false }
        // Refuse local-file execution schemes; http/https and app deep links (obsidian://, slack://, vscode://...) are allowed.
        let blocked: Set<String> = ["file", "javascript", "data", "vbscript"]
        guard !blocked.contains(scheme) else { return false }
        if scheme == "http" || scheme == "https" {
            return !(url.host?.isEmpty ?? true)
        }
        return true
    }
}

/// What a `TILE_KIND_HOST`, `TILE_KIND_ENCODER`, `TILE_KIND_WIDGET`, or host `TILE_KIND_TOGGLE` tile runs on this
/// computer (D-030, D-034, D-050).
public enum HostAction: Sendable, Equatable {
    case openApp(app: String, switchPageId: String)
    case openUrl(url: String, switchPageId: String)
    case shell(command: String, workingDir: String, switchPageId: String)
    case multi(steps: [HostStep])
    case switchPage(pageId: String)
    /// Host two-state toggle: runs `onSteps` when turning on, `offSteps` when turning off, replies with `TileUpdate.toggle_state`.
    case toggle(onSteps: [HostStep], offSteps: [HostStep])
    /// Live widget tile: pushes `TileUpdate(value_text, progress)` periodically (`clock`, `cpu`, `memory`, `volume`, or allowlisted `shell`).
    case widget(source: String, intervalSec: UInt32, command: String, workingDir: String)
    /// Virtual encoder tile: handles `EncoderEvent(delta, layer, pressed)` (`volume` built-in or allowlisted `shell` commands).
    case encoder(mode: String, cwCommand: String, ccwCommand: String, pressCommand: String, workingDir: String)
    /// Plugin action (Phase 5, D-060): forwards key/encoder/appear events to the registered plugin process.
    case plugin(pluginId: String, actionId: String, params: [String: JSONValue])

    public static let maxSteps = 20
    public static let widgetSources: Set<String> = ["clock", "cpu", "memory", "volume", "shell"]
    public static let encoderModes: Set<String> = ["volume", "shell"]

    public func json() -> JSONValue {
        switch self {
        case .openApp(let app, let switchPageId):
            var obj: [String: JSONValue] = ["kind": .string("openApp"), "app": .string(app)]
            if !switchPageId.isEmpty { obj["switchPageId"] = .string(switchPageId) }
            return .object(obj)
        case .openUrl(let url, let switchPageId):
            var obj: [String: JSONValue] = ["kind": .string("openUrl"), "url": .string(url)]
            if !switchPageId.isEmpty { obj["switchPageId"] = .string(switchPageId) }
            return .object(obj)
        case .shell(let command, let workingDir, let switchPageId):
            var obj: [String: JSONValue] = ["kind": .string("shell"), "command": .string(command)]
            if !workingDir.isEmpty { obj["workingDir"] = .string(workingDir) }
            if !switchPageId.isEmpty { obj["switchPageId"] = .string(switchPageId) }
            return .object(obj)
        case .multi(let steps):
            return ["kind": .string("multi"), "steps": .array(steps.map { $0.json() })]
        case .switchPage(let pageId):
            return ["kind": .string("switchPage"), "pageId": .string(pageId)]
        case .toggle(let onSteps, let offSteps):
            return [
                "kind": .string("toggle"),
                "onSteps": .array(onSteps.map { $0.json() }),
                "offSteps": .array(offSteps.map { $0.json() }),
            ]
        case .widget(let source, let intervalSec, let command, let workingDir):
            var obj: [String: JSONValue] = [
                "kind": .string("widget"),
                "source": .string(source),
                "intervalSec": .number(Double(intervalSec)),
            ]
            if !command.isEmpty { obj["command"] = .string(command) }
            if !workingDir.isEmpty { obj["workingDir"] = .string(workingDir) }
            return .object(obj)
        case .encoder(let mode, let cwCommand, let ccwCommand, let pressCommand, let workingDir):
            var obj: [String: JSONValue] = ["kind": .string("encoder"), "mode": .string(mode)]
            if !cwCommand.isEmpty { obj["cwCommand"] = .string(cwCommand) }
            if !ccwCommand.isEmpty { obj["ccwCommand"] = .string(ccwCommand) }
            if !pressCommand.isEmpty { obj["pressCommand"] = .string(pressCommand) }
            if !workingDir.isEmpty { obj["workingDir"] = .string(workingDir) }
            return .object(obj)
        case .plugin(let pluginId, let actionId, let params):
            return [
                "kind": .string("plugin"),
                "pluginId": .string(pluginId),
                "actionId": .string(actionId),
                "params": .object(params),
            ]
        }
    }

    public init(json: JSONValue) throws(LayoutError) {
        guard let obj = json.objectValue else { throw LayoutError("host action is not an object") }
        guard let kind = obj["kind"]?.stringValue else { throw LayoutError("host action kind missing") }

        func optionalPageId() throws(LayoutError) -> String {
            switch obj["switchPageId"] {
            case nil, .null, .string(""): return ""
            case .string(let pid):
                guard LayoutDocument.isValidId(pid) else { throw LayoutError("bad switchPageId") }
                return pid
            default: throw LayoutError("switchPageId is not a string")
            }
        }

        func optionalString(_ key: String, max: Int) throws(LayoutError) -> String {
            switch obj[key] {
            case nil, .null: return ""
            case .string(let s):
                guard s.utf8.count <= max else { throw LayoutError("\(key) too long") }
                return s
            default: throw LayoutError("\(key) is not a string")
            }
        }

        func parseStepArray(_ key: String) throws(LayoutError) -> [HostStep] {
            guard case .array(let raw)? = obj[key], raw.count <= Self.maxSteps else {
                throw LayoutError("bad \(key)")
            }
            var out: [HostStep] = []
            out.reserveCapacity(raw.count)
            for item in raw { out.append(try HostStep(json: item)) }
            return out
        }

        switch kind {
        case "openApp":
            guard let app = obj["app"]?.stringValue, !app.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  app.utf8.count <= HostStep.maxFieldBytes
            else { throw LayoutError("openApp: bad app") }
            self = .openApp(app: app, switchPageId: try optionalPageId())
        case "openUrl":
            guard let url = obj["url"]?.stringValue, HostStep.isSafeURLString(url),
                  url.utf8.count <= HostStep.maxFieldBytes
            else { throw LayoutError("openUrl: bad url") }
            self = .openUrl(url: url, switchPageId: try optionalPageId())
        case "shell":
            guard let cmd = obj["command"]?.stringValue, !cmd.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  cmd.utf8.count <= HostStep.maxCommandBytes
            else { throw LayoutError("shell: bad command") }
            self = .shell(command: cmd, workingDir: try optionalString("workingDir", max: HostStep.maxFieldBytes),
                          switchPageId: try optionalPageId())
        case "multi":
            self = .multi(steps: try parseStepArray("steps"))
        case "switchPage":
            guard let pid = obj["pageId"]?.stringValue, LayoutDocument.isValidId(pid)
            else { throw LayoutError("switchPage: bad pageId") }
            self = .switchPage(pageId: pid)
        case "toggle":
            let onSteps = obj["onSteps"] != nil ? try parseStepArray("onSteps") : []
            let offSteps = obj["offSteps"] != nil ? try parseStepArray("offSteps") : []
            self = .toggle(onSteps: onSteps, offSteps: offSteps)
        case "widget":
            guard let source = obj["source"]?.stringValue, Self.widgetSources.contains(source) else {
                throw LayoutError("widget: bad source")
            }
            let interval = obj["intervalSec"]?.integer(UInt32.self) ?? 5
            let clamped = min(max(interval, 1), 3600)
            let cmd = try optionalString("command", max: HostStep.maxCommandBytes)
            let wd = try optionalString("workingDir", max: HostStep.maxFieldBytes)
            self = .widget(source: source, intervalSec: clamped, command: cmd, workingDir: wd)
        case "encoder":
            guard let mode = obj["mode"]?.stringValue, Self.encoderModes.contains(mode) else {
                throw LayoutError("encoder: bad mode")
            }
            self = .encoder(
                mode: mode,
                cwCommand: try optionalString("cwCommand", max: HostStep.maxCommandBytes),
                ccwCommand: try optionalString("ccwCommand", max: HostStep.maxCommandBytes),
                pressCommand: try optionalString("pressCommand", max: HostStep.maxCommandBytes),
                workingDir: try optionalString("workingDir", max: HostStep.maxFieldBytes)
            )
        case "plugin":
            guard let pluginId = obj["pluginId"]?.stringValue, !pluginId.isEmpty, pluginId.utf8.count <= 48,
                  let actionId = obj["actionId"]?.stringValue, !actionId.isEmpty, actionId.utf8.count <= 64
            else { throw LayoutError("plugin: bad pluginId or actionId") }
            let paramsObj: [String: JSONValue]
            switch obj["params"] {
            case nil, .null: paramsObj = [:]
            case .object(let m): paramsObj = m
            default: throw LayoutError("plugin: params is not an object")
            }
            self = .plugin(pluginId: pluginId, actionId: actionId, params: paramsObj)
        default:
            throw LayoutError("unknown host action kind \(kind.prefix(32))")
        }
    }
}

/// Automatically switches a deck to `pageId` when the matching application becomes active on this computer (D-050).
public struct AppRule: Sendable, Equatable {
    public var id: String
    /// Bundle ID (e.g. `com.anthropic.claudefordesktop`) or app name (e.g. `Claude`).
    public var app: String
    /// Optional human-friendly display name shown in the editor.
    public var appName: String
    public var pageId: String
    public var enabled: Bool

    public init(id: String, app: String, appName: String = "", pageId: String, enabled: Bool = true) {
        self.id = id
        self.app = app
        self.appName = appName
        self.pageId = pageId
        self.enabled = enabled
    }

    public func matches(bundleId: String?, appName activeName: String?) -> Bool {
        guard enabled else { return false }
        let target = app.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !target.isEmpty else { return false }
        if let bundleId, !bundleId.isEmpty, bundleId.lowercased() == target { return true }
        if let activeName, !activeName.isEmpty, activeName.lowercased() == target { return true }
        let display = appName.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if !display.isEmpty, let activeName, activeName.lowercased() == display { return true }
        return false
    }

    public func json() -> JSONValue {
        var obj: [String: JSONValue] = [
            "id": .string(id),
            "app": .string(app),
            "pageId": .string(pageId),
            "enabled": .bool(enabled),
        ]
        if !appName.isEmpty { obj["appName"] = .string(appName) }
        return .object(obj)
    }

    public init(json: JSONValue) throws(LayoutError) {
        guard let obj = json.objectValue else { throw LayoutError("app rule is not an object") }
        guard let id = obj["id"]?.stringValue, !id.isEmpty, id.utf8.count <= 64 else {
            throw LayoutError("app rule: bad id")
        }
        guard let app = obj["app"]?.stringValue, !app.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              app.utf8.count <= 256
        else { throw LayoutError("app rule: bad app") }
        guard let pageId = obj["pageId"]?.stringValue, LayoutDocument.isValidId(pageId) else {
            throw LayoutError("app rule: bad pageId")
        }
        let appName: String
        switch obj["appName"] {
        case nil, .null: appName = ""
        case .string(let s): appName = String(s.prefix(128))
        default: throw LayoutError("app rule: appName is not a string")
        }
        let enabled = obj["enabled"]?.boolValue ?? true
        self.init(id: id, app: app, appName: appName, pageId: pageId, enabled: enabled)
    }
}

/// Computer-local host actions and per-app auto-switch rules for one deck (D-030).
/// Bindings are keyed by `"<pageId>/<keyId>"`.
public struct HostActionsConfig: Sendable, Equatable {
    public static let format = 1
    public static let maxBindings = 512
    public static let maxRules = 64

    public var bindings: [String: HostAction]
    public var appRules: [AppRule]
    public var autoSwitchEnabled: Bool

    public init(bindings: [String: HostAction] = [:], appRules: [AppRule] = [], autoSwitchEnabled: Bool = true) {
        self.bindings = bindings
        self.appRules = appRules
        self.autoSwitchEnabled = autoSwitchEnabled
    }

    public static func bindingKey(pageId: String, keyId: String) -> String {
        "\(pageId)/\(keyId)"
    }

    public static func isValidBindingKey(_ key: String) -> Bool {
        let parts = key.split(separator: "/", omittingEmptySubsequences: false)
        guard parts.count == 2 else { return false }
        return LayoutDocument.isValidId(String(parts[0])) && LayoutDocument.isValidId(String(parts[1]))
    }

    public func json() -> JSONValue {
        var bObj: [String: JSONValue] = [:]
        for (k, v) in bindings {
            bObj[k] = v.json()
        }
        return [
            "format": .number(Double(Self.format)),
            "bindings": .object(bObj),
            "appRules": .array(appRules.map { $0.json() }),
            "autoSwitchEnabled": .bool(autoSwitchEnabled),
        ]
    }

    public init(json: JSONValue) throws(LayoutError) {
        guard let obj = json.objectValue else { throw LayoutError("host actions config is not an object") }
        let allowed: Set<String> = ["format", "bindings", "appRules", "autoSwitchEnabled"]
        if let extra = obj.keys.first(where: { !allowed.contains($0) }) {
            throw LayoutError("unknown key \(extra.prefix(40))")
        }
        if let formatVal = obj["format"] {
            guard formatVal.integer(Int.self) == Self.format else { throw LayoutError("unknown host actions format") }
        }
        var bindings: [String: HostAction] = [:]
        if let rawBindings = obj["bindings"] {
            guard let map = rawBindings.objectValue, map.count <= Self.maxBindings else {
                throw LayoutError("bad bindings")
            }
            for (key, value) in map {
                guard Self.isValidBindingKey(key) else { throw LayoutError("bad binding key \(key.prefix(40))") }
                bindings[key] = try HostAction(json: value)
            }
        }
        var rules: [AppRule] = []
        if let rawRules = obj["appRules"] {
            guard case .array(let list) = rawRules, list.count <= Self.maxRules else {
                throw LayoutError("bad appRules")
            }
            for item in list {
                rules.append(try AppRule(json: item))
            }
        }
        let autoSwitch = obj["autoSwitchEnabled"]?.boolValue ?? true
        self.init(bindings: bindings, appRules: rules, autoSwitchEnabled: autoSwitch)
    }
}

/// SHA-256 allowlist for shell/script commands approved on this computer (D-034, Golden Rule 6).
/// A command cannot run until its exact `(command, workingDir)` hash has been approved by the user on this host.
public struct CommandAllowlist: Sendable, Equatable {
    public private(set) var hashes: Set<String>

    public init(hashes: Set<String> = []) {
        self.hashes = hashes
    }

    public static func hash(command: String, workingDir: String = "") -> String {
        var payload = Data(command.utf8)
        payload.append(0)
        payload.append(contentsOf: workingDir.utf8)
        let digest = SHA256.hash(data: payload)
        return digest.map { String(format: "%02x", $0) }.joined()
    }

    /// The hash that approves opening an application outside the usual folders (`AppLocator`). Never equal to a command's:
    /// what a command's hash covers always has a zero byte, this never does.
    static func hash(app: String) -> String? {
        let app = app.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !app.isEmpty, !app.contains("\0") else { return nil }
        return SHA256.hash(data: Data("deckpult-open-app\n\(app)".utf8)).map { String(format: "%02x", $0) }.joined()
    }

    public func isApproved(app: String) -> Bool {
        Self.hash(app: app).map(hashes.contains) ?? false
    }

    public mutating func setApproved(_ approved: Bool, app: String) {
        guard let hash = Self.hash(app: app) else { return }
        if approved { hashes.insert(hash) } else { hashes.remove(hash) }
    }

    public static func isValidHash(_ hash: String) -> Bool {
        hash.utf8.count == 64 && hash.utf8.allSatisfy {
            (0x30...0x39).contains($0) || (0x61...0x66).contains($0)
        }
    }

    public func isApproved(command: String, workingDir: String = "") -> Bool {
        hashes.contains(Self.hash(command: command, workingDir: workingDir))
    }

    @discardableResult
    public mutating func approve(command: String, workingDir: String = "") -> String {
        let h = Self.hash(command: command, workingDir: workingDir)
        hashes.insert(h)
        return h
    }

    public mutating func revoke(hash: String) {
        hashes.remove(hash)
    }
}

/// Metadata about an installed or running application on this computer (for the editor's app picker).
public struct InstalledAppInfo: Sendable, Equatable {
    public var name: String
    public var bundleId: String
    public var path: String

    public init(name: String, bundleId: String, path: String) {
        self.name = name
        self.bundleId = bundleId
        self.path = path
    }

    public func json() -> JSONValue {
        ["name": .string(name), "bundleId": .string(bundleId), "path": .string(path)]
    }
}

/// Persists per-device `HostActionsConfig` under `<root>/actions/<device_id>.json` and the per-computer
/// `CommandAllowlist` under `<root>/allowlist.json` using atomic temp-file writes.
public final class HostActionStore {
    public let root: URL
    private let actionsDir: URL
    private let allowlistURL: URL
    private let fileManager = FileManager.default
    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")

    public init(root: URL) {
        self.root = root
        self.actionsDir = root.appending(path: "actions", directoryHint: .isDirectory)
        self.allowlistURL = root.appending(path: "allowlist.json", directoryHint: .notDirectory)
    }

    private func ensureDir() throws(DocumentStore.StoreError) {
        do {
            try fileManager.createDirectory(at: actionsDir, withIntermediateDirectories: true)
        } catch {
            throw .io("cannot create \(actionsDir.path): \(error)")
        }
    }

    private func configURL(for deviceId: String) throws(DocumentStore.StoreError) -> URL {
        guard SessionMachine.isValidDeviceId(deviceId) else { throw .badId }
        return actionsDir.appending(path: "\(deviceId).json", directoryHint: .notDirectory)
    }

    public func loadAllConfigs() -> [String: HostActionsConfig] {
        try? ensureDir()
        var out: [String: HostActionsConfig] = [:]
        let names = (try? fileManager.contentsOfDirectory(atPath: actionsDir.path)) ?? []
        for name in names.sorted() where name.hasSuffix(".json") {
            let deviceId = String(name.dropLast(5))
            guard SessionMachine.isValidDeviceId(deviceId) else { continue }
            let url = actionsDir.appending(path: name, directoryHint: .notDirectory)
            do {
                let data = try Data(contentsOf: url)
                out[deviceId] = try HostActionsConfig(json: try JSONValue.parse(data))
            } catch {
                Self.log.error("cannot read actions file \(name, privacy: .public): \(String(describing: error), privacy: .public)")
            }
        }
        return out
    }

    public func loadConfig(for deviceId: String) -> HostActionsConfig {
        guard let url = try? configURL(for: deviceId),
              let data = try? Data(contentsOf: url),
              let json = try? JSONValue.parse(data),
              let cfg = try? HostActionsConfig(json: json)
        else { return HostActionsConfig() }
        return cfg
    }

    public func saveConfig(_ config: HostActionsConfig, for deviceId: String) throws(DocumentStore.StoreError) {
        let url = try configURL(for: deviceId)
        try ensureDir()
        try atomicWrite(config.json().encoded(), to: url)
    }

    public func deleteConfig(for deviceId: String) throws(DocumentStore.StoreError) {
        let url = try configURL(for: deviceId)
        do {
            if fileManager.fileExists(atPath: url.path) { try fileManager.removeItem(at: url) }
        } catch {
            throw .io("cannot delete \(url.lastPathComponent): \(error)")
        }
    }

    public func loadAllowlist() -> CommandAllowlist {
        guard let data = try? Data(contentsOf: allowlistURL),
              let json = try? JSONValue.parse(data),
              case .array(let items)? = json["hashes"]
        else { return CommandAllowlist() }
        var set = Set<String>()
        for item in items {
            if let s = item.stringValue, CommandAllowlist.isValidHash(s) { set.insert(s) }
        }
        return CommandAllowlist(hashes: set)
    }

    public func saveAllowlist(_ allowlist: CommandAllowlist) throws(DocumentStore.StoreError) {
        try ensureDir()
        let json: JSONValue = [
            "format": .number(1),
            "hashes": .array(allowlist.hashes.sorted().map(JSONValue.string)),
        ]
        try atomicWrite(json.encoded(), to: allowlistURL)
    }

    private func atomicWrite(_ data: Data, to url: URL) throws(DocumentStore.StoreError) {
        let temp = url.deletingLastPathComponent()
            .appending(path: ".\(url.lastPathComponent).\(UUID().uuidString).tmp", directoryHint: .notDirectory)
        do {
            try data.write(to: temp, options: .withoutOverwriting)
            _ = try fileManager.replaceItemAt(url, withItemAt: temp)
        } catch {
            try? fileManager.removeItem(at: temp)
            throw .io("cannot write \(url.lastPathComponent): \(error)")
        }
    }
}
