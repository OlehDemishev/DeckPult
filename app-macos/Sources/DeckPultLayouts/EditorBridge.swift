import DeckPultLink
import DeckPultProtocol
import Foundation
import os

/// The editor's side of the app (docs/EDITOR.md, "Bridge"): JSON requests in, responses and events out. Knows nothing
/// of WebKit: the window hands it the text of each message and gives it a way to post text back.
///
/// Parameters are checked strictly: unknown keys, wrong types and malformed ids are `bad_request`. Nothing a message
/// carries (layouts, labels, text actions, icons) is logged; method names and error codes are.
@MainActor
public final class EditorBridge {
    public struct AppInfo: Sendable, Equatable {
        public var platform: String
        public var appVersion: String
        /// en, de or uk.
        public var language: String

        public init(platform: String = "macos", appVersion: String, language: String) {
            self.platform = platform
            self.appVersion = appVersion
            self.language = language
        }
    }

    /// Error codes of docs/EDITOR.md.
    public enum Code: String, Sendable {
        case badRequest = "bad_request"
        case unknownMethod = "unknown_method"
        case notFound = "not_found"
        case notConnected = "not_connected"
        case invalidLayout = "invalid_layout"
        case invalidIcon = "invalid_icon"
        case storage
        case busy
    }

    struct Failure: Error {
        var code: Code
        var detail: String?
        init(_ code: Code, _ detail: String? = nil) {
            self.code = code
            self.detail = detail
        }
    }

    /// Longest message accepted (a layout of 32 full pages as JSON stays far below this).
    public static let maxMessageBytes = 8 << 20

    private let sync: LayoutSync
    private let actions: ActionEngine?
    private let plugins: PluginHub?
    private let listApps: @MainActor () -> [InstalledAppInfo]
    private let info: AppInfo
    private let isLight: @MainActor (String) -> Bool
    private let tiles: @MainActor (String) -> [DPTileUpdate]
    /// The deck whose live values the editor asked for, and the event with the next ones.
    private var watched: String?
    private var tilesTask: Task<Void, Never>?
    private let forgetKey: @MainActor (String) async throws -> Void
    private let post: @MainActor (String) -> Void
    private var observer: UUID?
    /// Events are dropped until the editor asked for `app.info` (it reads the state first).
    public private(set) var ready = false
    /// The deck chosen in the app's menu.
    public private(set) var selected: String?
    private var smartHomeWanted = false
    private var presetsWanted = false

    static let log = Logger(subsystem: "org.deckpult.app", category: "bridge")

    /// - Parameters:
    ///   - isLight: whether a deck shows light colours; call `appearanceChanged()` when an answer changes.
    ///   - tiles: the live values of a deck's tiles; call `tilesChanged(_:)` when they change.
    ///   - forgetKey: deletes the deck's Wi-Fi key (`device.forget`).
    ///   - post: sends one text message to the editor.
    public init(sync: LayoutSync, actions: ActionEngine? = nil, plugins: PluginHub? = nil,
                listApps: @escaping @MainActor () -> [InstalledAppInfo] = { [] },
                info: AppInfo, isLight: @escaping @MainActor (String) -> Bool = { _ in false },
                tiles: @escaping @MainActor (String) -> [DPTileUpdate] = { _ in [] },
                forgetKey: @escaping @MainActor (String) async throws -> Void,
                post: @escaping @MainActor (String) -> Void) {
        self.sync = sync
        self.actions = actions
        self.plugins = plugins
        self.listApps = listApps
        self.info = info
        self.isLight = isLight
        self.tiles = tiles
        self.forgetKey = forgetKey
        self.post = post
        observer = sync.observe { [weak self] event in self?.forward(event) }
    }

    /// Stops forwarding events (the window closed).
    public func close() {
        if let observer { sync.removeObserver(observer) }
        observer = nil
        ready = false
        stopTiles()
    }

    /// The page (re)loaded: it has to ask for `app.info` again before it gets events.
    public func pageLoaded() {
        ready = false
        stopTiles()
    }

    private func stopTiles() {
        watched = nil
        tilesTask?.cancel()
        tilesTask = nil
    }

    /// Live values of a deck's tiles changed. Several changes in a row become one event, for the deck in the preview only.
    public func tilesChanged(_ deviceId: String) {
        guard ready, deviceId == watched, tilesTask == nil else { return }
        tilesTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(150))
            guard let self, !Task.isCancelled else { return }
            tilesTask = nil
            if let watched { send(event: "tiles.changed", ["deviceId": .string(watched), "tiles": tilesJSON(watched)]) }
        }
    }

    private func tilesJSON(_ deviceId: String) -> JSONValue {
        .array(tiles(deviceId).sorted { ($0.pageID, $0.keyID) < ($1.pageID, $1.keyID) }.map { tile in
            var fields: [String: JSONValue] = ["pageId": .string(tile.pageID), "keyId": .string(tile.keyID)]
            if tile.hasLabel { fields["label"] = .string(tile.label) }
            if tile.hasValueText { fields["valueText"] = .string(tile.valueText) }
            if tile.hasProgress { fields["progress"] = .number(Double(tile.progress)) }
            if tile.hasBgColor { fields["bgColor"] = .number(Double(tile.bgColor)) }
            if tile.hasIconID { fields["iconId"] = .string(tile.iconID) }
            if tile.hasToggleState { fields["on"] = .bool(tile.toggleState) }
            return .object(fields)
        })
    }

    /// The user chose "Smart home" in the app: its window opens in the editor, once the page is there.
    public func openSmartHome() {
        guard ready else { return smartHomeWanted = true }
        send(event: "home.open", [:])
    }

    /// The setup guide offers ready-made pages: their dialog opens in the editor, once the page is there.
    public func openPresets() {
        guard ready else { return presetsWanted = true }
        send(event: "presets.open", [:])
    }

    /// The user chose a deck in the app's menu.
    public func select(_ deviceId: String?) {
        selected = deviceId
        if let deviceId, ready { send(event: "device.select", ["deviceId": .string(deviceId)]) }
    }

    /// A deck changed between dark and light: the preview follows.
    public func appearanceChanged() {
        send(event: "devices.changed", ["devices": devicesJSON()])
    }

    // MARK: - Requests

    /// Handles one message from the editor. Answers go out through `post`, possibly later and in any order.
    public func receive(_ text: String) {
        guard text.utf8.count <= Self.maxMessageBytes, let message = try? JSONValue.parse(text, maxBytes: Self.maxMessageBytes),
              let object = message.objectValue
        else {
            Self.log.error("dropped a message that is not a JSON object")
            return
        }
        guard let id = object["id"], Self.isValidId(id) else {
            Self.log.error("dropped a request without a valid id")
            return
        }
        guard let method = object["method"]?.stringValue,
              object.keys.allSatisfy({ ["id", "method", "params"].contains($0) })
        else { return respond(id, Failure(.badRequest, "request needs id, method and optional params only")) }
        let params: [String: JSONValue]
        switch object["params"] {
        case nil, .null: params = [:]
        case .object(let values): params = values
        default: return respond(id, Failure(.badRequest, "params is not an object"))
        }

        if method == "device.forget" {
            Task { await self.forget(id: id, params: params) }
            return
        }
        if let asyncMethod = asyncMethod(method) {
            Task {
                do {
                    respond(id, result: try await asyncMethod(params))
                } catch let failure as Failure {
                    respond(id, failure)
                } catch {
                    respond(id, Failure(.storage, String(describing: error)))
                }
            }
            return
        }
        if method == "actions.test" {
            Task { await self.testAction(id: id, params: params) }
            return
        }
        do {
            respond(id, result: try handle(method, params))
        } catch let failure as Failure {
            respond(id, failure)
        } catch {
            respond(id, Failure(.storage, String(describing: error)))
        }
    }

    private static func isValidId(_ id: JSONValue) -> Bool {
        switch id {
        case .number(let value): value == value.rounded() && abs(value) <= 9_007_199_254_740_991
        case .string(let value): value.utf8.count <= 64
        default: false
        }
    }

    private func handle(_ method: String, _ params: [String: JSONValue]) throws -> JSONValue {
        switch method {
        case "app.info":
            try Self.check(params, required: [])
            ready = true
            return [
                "platform": .string(info.platform),
                "appVersion": .string(info.appVersion),
                "language": .string(info.language),
            ]

        case "devices.list":
            try Self.check(params, required: [])
            // Not with app.info: the editor drops events until it has that answer.
            if smartHomeWanted {
                smartHomeWanted = false
                openSmartHome()
            }
            if presetsWanted {
                presetsWanted = false
                openPresets()
            }
            return ["devices": devicesJSON(), "selected": selected.map(JSONValue.string) ?? .null]

        case "device.rename":
            try Self.check(params, required: ["deviceId", "name"])
            let deviceId = try Self.deviceId(params)
            guard let raw = params["name"]?.stringValue else { throw Failure(.badRequest, "name is not a string") }
            let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            guard name.count <= 40 else { throw Failure(.badRequest, "name longer than 40 characters") }
            guard !name.unicodeScalars.contains(where: { $0.properties.generalCategory == .control }) else {
                throw Failure(.badRequest, "name contains control characters")
            }
            try Self.map { () throws(SyncError) in try sync.rename(deviceId, to: name) }
            return [:]

        case "tiles.get":
            try Self.check(params, required: ["deviceId"])
            let deviceId = try Self.deviceId(params)
            stopTiles()
            watched = deviceId
            return ["tiles": tilesJSON(deviceId)]

        case "layout.get":
            try Self.check(params, required: ["deviceId"])
            let deviceId = try Self.deviceId(params)
            let (layout, status) = try Self.map { () throws(SyncError) in try sync.document(for: deviceId) }
            return ["layout": layout?.json() ?? .null, "sync": status.json()]

        case "layout.save":
            try Self.check(params, required: ["deviceId", "layout"])
            let deviceId = try Self.deviceId(params)
            let document: LayoutDocument
            do {
                document = try LayoutDocument(json: params["layout"] ?? .null)
            } catch {
                throw Failure(.invalidLayout, error.detail)
            }
            let stored = try Self.map { () throws(SyncError) in try sync.save(document, for: deviceId) }
            return ["layout": stored.json()]

        case "layout.send":
            try Self.check(params, required: ["deviceId"])
            let deviceId = try Self.deviceId(params)
            try Self.map { () throws(SyncError) in try sync.requestSend(for: deviceId) }
            return [:]

        case "layout.resolve":
            try Self.check(params, required: ["deviceId", "keep"])
            let deviceId = try Self.deviceId(params)
            guard let keep = params["keep"]?.stringValue.flatMap(ConflictSide.init(rawValue:)) else {
                throw Failure(.badRequest, "keep is not computer or deck")
            }
            try Self.map { () throws(SyncError) in try sync.resolve(deviceId, keep: keep) }
            return [:]

        case "icon.put":
            try Self.check(params, required: ["data"])
            guard let text = params["data"]?.stringValue else { throw Failure(.badRequest, "data is not a string") }
            // Base64 of the largest icon file, with padding.
            guard text.utf8.count <= (IconFile.maxSize + 2) / 3 * 4, let data = Data(base64Encoded: text) else {
                throw Failure(.invalidIcon, "data is not base64 of an icon file")
            }
            let id = try Self.map { () throws(SyncError) in try sync.putIcon(data) }
            return ["iconId": .string(id)]

        case "icon.get":
            try Self.check(params, required: ["iconId"])
            guard let iconId = params["iconId"]?.stringValue, IconFile.isUploadedId(iconId) else {
                throw Failure(.badRequest, "iconId is not an uploaded icon id")
            }
            let data = try Self.map { () throws(SyncError) in try sync.icon(iconId) }
            return ["data": .string(data.base64EncodedString())]

        case "actions.get":
            try Self.check(params, required: ["deviceId"])
            let deviceId = try Self.deviceId(params)
            guard let actions else {
                return ["config": HostActionsConfig().json(), "approvedHashes": .array([])]
            }
            let cfg = actions.config(for: deviceId)
            return [
                "config": cfg.json(),
                "approvedHashes": .array(actions.approvedHashes.map(JSONValue.string)),
            ]

        case "actions.save":
            try Self.check(params, required: ["deviceId", "config"])
            let deviceId = try Self.deviceId(params)
            let config: HostActionsConfig
            do {
                config = try HostActionsConfig(json: params["config"] ?? .null)
            } catch {
                throw Failure(.badRequest, error.detail)
            }
            guard let actions else {
                return ["config": config.json(), "approvedHashes": .array([])]
            }
            let stored: HostActionsConfig
            do {
                stored = try actions.saveConfig(config, for: deviceId)
            } catch {
                throw Failure(.storage, String(describing: error))
            }
            return [
                "config": stored.json(),
                "approvedHashes": .array(actions.approvedHashes.map(JSONValue.string)),
            ]

        case "actions.approve":
            try Self.check(params, required: ["command"], optional: ["workingDir"])
            guard let command = params["command"]?.stringValue,
                  !command.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  command.utf8.count <= HostStep.maxCommandBytes
            else { throw Failure(.badRequest, "bad command") }
            let wd: String
            switch params["workingDir"] {
            case nil, .null: wd = ""
            case .string(let s):
                guard s.utf8.count <= HostStep.maxFieldBytes else { throw Failure(.badRequest, "workingDir too long") }
                wd = s
            default: throw Failure(.badRequest, "workingDir is not a string")
            }
            guard let actions else {
                let h = CommandAllowlist.hash(command: command, workingDir: wd)
                return ["hash": .string(h), "approvedHashes": .array([.string(h)])]
            }
            do {
                let h = try actions.approveCommand(command, workingDir: wd)
                return ["hash": .string(h), "approvedHashes": .array(actions.approvedHashes.map(JSONValue.string))]
            } catch {
                throw Failure(.storage, String(describing: error))
            }

        case "actions.revoke":
            try Self.check(params, required: ["hash"])
            guard let hash = params["hash"]?.stringValue, CommandAllowlist.isValidHash(hash) else {
                throw Failure(.badRequest, "bad hash")
            }
            guard let actions else { return ["approvedHashes": .array([])] }
            do {
                try actions.revokeHash(hash)
                return ["approvedHashes": .array(actions.approvedHashes.map(JSONValue.string))]
            } catch {
                throw Failure(.storage, String(describing: error))
            }

        case "apps.list":
            try Self.check(params, required: [])
            return ["apps": .array(listApps().map { $0.json() })]

        case "plugins.list":
            try Self.check(params, required: [])
            return [
                "plugins": .array(plugins?.manifests ?? []),
                "connected": .bool((plugins?.connectedClients ?? 0) > 0),
                "problem": plugins?.hostProblem?().map(JSONValue.string) ?? .null,
            ]

        default:
            throw Failure(.unknownMethod)
        }
    }

    /// Methods that wait for the Keychain or the file system.
    private func asyncMethod(_ method: String) -> (@MainActor ([String: JSONValue]) async throws -> JSONValue)? {
        switch method {
        case "plugins.getSettings":
            return { [plugins] params in
                try Self.check(params, required: ["pluginId"])
                let pluginId = try Self.pluginId(params)
                return ["settings": .object(await plugins?.editorSettings(for: pluginId) ?? [:])]
            }

        case "plugins.saveSettings":
            return { [plugins] params in
                try Self.check(params, required: ["pluginId", "settings"])
                let pluginId = try Self.pluginId(params)
                guard let settings = params["settings"]?.objectValue else {
                    throw Failure(.badRequest, "settings is not an object")
                }
                try await plugins?.saveEditorSettings(settings, for: pluginId)
                return ["settings": .object(await plugins?.editorSettings(for: pluginId) ?? settings)]
            }

        case "apps.approval", "apps.approve", "apps.revoke":
            return { [actions] params in
                try Self.check(params, required: ["app"])
                guard let app = params["app"]?.stringValue, app.utf8.count <= HostStep.maxFieldBytes else {
                    throw Failure(.badRequest, "bad app")
                }
                if method != "apps.approval" { try actions?.setApproved(method == "apps.approve", app: app) }
                let (needed, approved) = await actions?.appApproval(app) ?? (false, false)
                return ["needed": .bool(needed), "approved": .bool(approved)]
            }

        default:
            return nil
        }
    }

    private func testAction(id: JSONValue, params: [String: JSONValue]) async {
        do {
            try Self.check(params, required: ["deviceId", "pageId", "keyId"])
            let deviceId = try Self.deviceId(params)
            guard let pageId = params["pageId"]?.stringValue, LayoutDocument.isValidId(pageId),
                  let keyId = params["keyId"]?.stringValue, LayoutDocument.isValidId(keyId)
            else { throw Failure(.badRequest, "bad pageId or keyId") }
            guard let actions else {
                respond(id, result: ["ok": .bool(false), "error": .string("not_configured")])
                return
            }
            do {
                try await actions.runBinding(deviceId: deviceId, pageId: pageId, keyId: keyId)
                respond(id, result: ["ok": .bool(true)])
            } catch {
                respond(id, result: ["ok": .bool(false), "error": .string(error.code)])
            }
        } catch let failure as Failure {
            respond(id, failure)
        } catch {
            respond(id, Failure(.storage, String(describing: error)))
        }
    }

    private func forget(id: JSONValue, params: [String: JSONValue]) async {
        do {
            try Self.check(params, required: ["deviceId"])
            let deviceId = try Self.deviceId(params)
            guard let deck = sync.deck(deviceId) else { throw Failure(.notFound) }
            // A lost phone may stay connected for ever; without its key it is gone at once and has no pages of its own.
            guard !deck.connected || deck.isWebDeck else { throw Failure(.busy, "the deck is connected") }
            do {
                try await forgetKey(deviceId)
            } catch {
                throw Failure(.storage, "cannot delete the Wi-Fi key")
            }
            try Self.map { () throws(SyncError) in try sync.forget(deviceId) }
            try? actions?.forgetDevice(deviceId)
            if selected == deviceId { selected = nil }
            respond(id, result: [:])
        } catch let failure as Failure {
            respond(id, failure)
        } catch {
            respond(id, Failure(.storage, String(describing: error)))
        }
    }

    // MARK: - Parameters

    private static func check(_ params: [String: JSONValue], required: Set<String>,
                              optional: Set<String> = []) throws(Failure) {
        let allowed = required.union(optional)
        if let extra = params.keys.first(where: { !allowed.contains($0) }) {
            throw Failure(.badRequest, "unknown parameter \(extra.prefix(40))")
        }
        if let missing = required.first(where: { params[$0] == nil }) {
            throw Failure(.badRequest, "missing parameter \(missing)")
        }
    }

    private static func deviceId(_ params: [String: JSONValue]) throws(Failure) -> String {
        guard let id = params["deviceId"]?.stringValue, SessionMachine.isValidDeviceId(id) else {
            throw Failure(.badRequest, "deviceId is not a device id")
        }
        return id
    }

    private static func pluginId(_ params: [String: JSONValue]) throws(Failure) -> String {
        guard let id = params["pluginId"]?.stringValue, PluginHub.isValidPluginId(id) else {
            throw Failure(.badRequest, "bad pluginId")
        }
        return id
    }

    private static func map<T>(_ body: () throws(SyncError) -> T) throws(Failure) -> T {
        do {
            return try body()
        } catch {
            switch error {
            case .notFound: throw Failure(.notFound)
            case .busy(let detail): throw Failure(.busy, detail)
            case .invalidLayout(let detail): throw Failure(.invalidLayout, detail)
            case .invalidIcon(let detail): throw Failure(.invalidIcon, detail)
            case .storage(let detail): throw Failure(.storage, detail)
            }
        }
    }

    // MARK: - Output

    private func devicesJSON() -> JSONValue {
        .array(sync.decks.map { deck in
            guard case .object(var fields) = deck.json() else { return deck.json() }
            fields["light"] = .bool(isLight(deck.deviceId))
            return .object(fields)
        })
    }

    private func respond(_ id: JSONValue, result: JSONValue) {
        post(JSONValue.object(["id": id, "result": result]).text())
    }

    private func respond(_ id: JSONValue, _ failure: Failure) {
        Self.log.info("request answered with \(failure.code.rawValue, privacy: .public)")
        var error: [String: JSONValue] = ["code": .string(failure.code.rawValue)]
        if let detail = failure.detail { error["detail"] = .string(detail) }
        post(JSONValue.object(["id": id, "error": .object(error)]).text())
    }

    private func send(event: String, _ params: JSONValue) {
        guard ready else { return }
        post(JSONValue.object(["event": .string(event), "params": params]).text())
    }

    private func forward(_ event: LayoutEvent) {
        switch event {
        case .devicesChanged:
            send(event: "devices.changed", ["devices": devicesJSON()])
        case .layoutChanged(let deviceId, let layout):
            send(event: "layout.changed", ["deviceId": .string(deviceId), "layout": layout.json()])
        case .syncChanged(let deviceId, let sync):
            send(event: "sync.changed", ["deviceId": .string(deviceId), "sync": sync.json()])
        }
    }
}
