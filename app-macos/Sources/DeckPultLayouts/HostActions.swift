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

/// What a `TILE_KIND_HOST` tile runs on this computer when pressed (D-030, D-034, D-050).
/// Every action can optionally switch the deck to `switchPageId` (e.g. open Claude and show the Claude commands page).
public enum HostAction: Sendable, Equatable {
    case openApp(app: String, switchPageId: String)
    case openUrl(url: String, switchPageId: String)
    case shell(command: String, workingDir: String, switchPageId: String)
    case multi(steps: [HostStep])
    case switchPage(pageId: String)

    public static let maxSteps = 20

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
            let wd: String
            switch obj["workingDir"] {
            case nil, .null: wd = ""
            case .string(let s):
                guard s.utf8.count <= HostStep.maxFieldBytes else { throw LayoutError("shell: workingDir too long") }
                wd = s
            default: throw LayoutError("shell: workingDir is not a string")
            }
            self = .shell(command: cmd, workingDir: wd, switchPageId: try optionalPageId())
        case "multi":
            guard case .array(let rawSteps)? = obj["steps"], rawSteps.count <= Self.maxSteps
            else { throw LayoutError("multi: bad steps") }
            var parsed: [HostStep] = []
            parsed.reserveCapacity(rawSteps.count)
            for item in rawSteps {
                parsed.append(try HostStep(json: item))
            }
            self = .multi(steps: parsed)
        case "switchPage":
            guard let pid = obj["pageId"]?.stringValue, LayoutDocument.isValidId(pid)
            else { throw LayoutError("switchPage: bad pageId") }
            self = .switchPage(pageId: pid)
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
