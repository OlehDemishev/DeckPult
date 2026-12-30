import CryptoKit
import DeckPultLink
import DeckPultProtocol
import Foundation
import Network
import os

/// Loopback-only (`127.0.0.1`) WebSocket server bridging the shared `plugin-host` (and third-party plugin executables)
/// to connected DeckPult devices (D-060, D-061).
///
/// Security: binds strictly to `127.0.0.1` and requires a per-session random 256-bit `token` in the first `register`
/// message. Until then a connection may send little, does not stay long and is one of few; one from a web page is refused
/// at once. Plugin settings stay on this computer, in the Keychain (D-030). A connection gets the settings and events of
/// the plugins it registered and no others, and can change only theirs.
@MainActor
public final class PluginHub {
    /// What a connection may do before it has registered.
    public struct Limits: Sendable {
        public var maxUnregistered = 8
        public var registerTimeout = Duration.seconds(5)
        /// Far more than the manifests of all our plugins take.
        public var maxRegisterBytes = 256 * 1024

        public init() {}
    }

    public let token: String
    public private(set) var port: UInt16 = 0
    /// Plugins of all connections, as they announced themselves.
    public var manifests: [JSONValue] { sessions.values.sorted { $0.order < $1.order }.flatMap(\.manifests) }
    public var connectedClients: Int { sessions.values.filter(\.authenticated).count }
    /// What plugins wait on the user for (the menu bar panel shows it).
    public let requests = PluginRequests()
    /// Claude's questions on the decks (D-071). Nil: this app cannot answer them, and plugins are not told of the feature.
    public var questions: DeckQuestions?
    /// Why there are no plugins, if the app knows (`PluginHostProcess.Problem`).
    public var hostProblem: (@MainActor () -> String?)?

    private let registry: DeviceRegistry
    private let language: String
    private let limits: Limits
    private let vault: PluginSettingsVault
    private let oldSettingsFolder: URL
    private var listener: NWListener?
    private var sessions: [UUID: PluginSocket] = [:]
    private var connections = 0
    private var settingsCache: [String: [String: JSONValue]] = [:]
    private var loading: Task<Void, Never>?
    private let onRegistered: (@MainActor () -> Void)?
    /// A connection wants a page kept open on a deck, or (page nil) no longer; deck nil: the connection is gone.
    var onHoldPage: (@MainActor (_ connection: UUID, _ deviceId: String?, _ pageId: String?) -> Void)?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "plugins")

    /// - Parameters:
    ///   - storeRoot: the data folder; settings files from before the Keychain are in its `plugins` folder.
    ///   - language: what the app shows its own texts in ("en", "de", "uk"); plugins use it for the texts on tiles.
    public init(storeRoot: URL, registry: DeviceRegistry, settingsStore: any PluginSettingsStore, language: String,
                limits: Limits = Limits(), onRegistered: (@MainActor () -> Void)? = nil) {
        oldSettingsFolder = storeRoot.appending(path: "plugins", directoryHint: .isDirectory)
        vault = PluginSettingsVault(store: settingsStore)
        self.registry = registry
        self.language = language
        self.limits = limits
        self.onRegistered = onRegistered
        var bytes = [UInt8](repeating: 0, count: 32)
        precondition(SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes) == errSecSuccess, "no random numbers")
        self.token = bytes.map { String(format: "%02x", $0) }.joined()
    }

    public func start() throws {
        guard listener == nil else { return }
        let params = NWParameters.tcp
        params.requiredLocalEndpoint = NWEndpoint.hostPort(host: .ipv4(.loopback), port: .any)
        let nwListener = try NWListener(using: params)
        nwListener.stateUpdateHandler = { [weak self] state in
            Task { @MainActor [weak self] in
                guard let self else { return }
                if case .ready = state, let bound = nwListener.port?.rawValue {
                    self.port = bound
                    Self.log.info("plugin server listening on 127.0.0.1:\(bound, privacy: .public)")
                } else if case .failed(let error) = state {
                    Self.log.error("plugin server failed: \(String(describing: error), privacy: .public)")
                }
            }
        }
        nwListener.newConnectionHandler = { [weak self] conn in
            Task { @MainActor [weak self] in
                self?.accept(conn)
            }
        }
        nwListener.start(queue: DispatchQueue(label: "org.deckpult.plugins.ws"))
        listener = nwListener
    }

    /// Waits briefly for the ephemeral loopback port to bind.
    public func waitUntilReady(timeoutMs: Int = 2000) async -> UInt16 {
        let deadline = ContinuousClock.now + .milliseconds(timeoutMs)
        while port == 0 && ContinuousClock.now < deadline {
            try? await Task.sleep(for: .milliseconds(10))
        }
        return port
    }

    public func stop() {
        listener?.cancel()
        listener = nil
        for s in sessions.values { s.close() }
        sessions.removeAll()
        port = 0
    }

    // MARK: - Settings persistence

    public nonisolated static func isValidPluginId(_ id: String) -> Bool {
        let bytes = Array(id.utf8)
        guard (1...48).contains(bytes.count) else { return false }
        return bytes.allSatisfy {
            (0x30...0x39).contains($0) || (0x41...0x5A).contains($0) || (0x61...0x7A).contains($0)
                || $0 == UInt8(ascii: "-") || $0 == UInt8(ascii: "_") || $0 == UInt8(ascii: ".")
        }
    }

    public func settings(for pluginId: String) async -> [String: JSONValue] {
        await settingsLoaded()
        return settingsCache[pluginId] ?? [:]
    }

    /// What the editor may see. Fields whose name starts with `_` stay between the plugin and the store (Matter keys).
    public func editorSettings(for pluginId: String) async -> [String: JSONValue] {
        await settings(for: pluginId).filter { !Self.isPrivateField($0.key) }
    }

    /// Changes from the editor; private fields among them are ignored.
    public func saveEditorSettings(_ changes: [String: JSONValue], for pluginId: String) async throws(DocumentStore.StoreError) {
        try await saveSettings(changes.filter { !Self.isPrivateField($0.key) }, for: pluginId)
    }

    private nonisolated static func isPrivateField(_ name: String) -> Bool { name.hasPrefix("_") }

    /// Fields that are not among the changes stay as they are: the editor and the plugin may save at the same time.
    public func saveSettings(_ changes: [String: JSONValue], for pluginId: String) async throws(DocumentStore.StoreError) {
        guard Self.isValidPluginId(pluginId) else { throw .badId }
        await settingsLoaded()
        let before = settingsCache[pluginId]
        let settings = (before ?? [:]).merging(changes) { $1 }
        // Before the store is done, so that a save that comes meanwhile builds on this one.
        settingsCache[pluginId] = settings
        do {
            try await vault.save(settings, for: pluginId)
        } catch {
            if settingsCache[pluginId] == settings { settingsCache[pluginId] = before }
            throw .io("cannot save plugin settings: \(error)")
        }
        send([
            "event": .string("settingsChanged"),
            "pluginId": .string(pluginId),
            "settings": .object(settings),
        ], to: pluginId)
    }

    /// The Keychain is read once, off the main actor, when settings are first needed.
    private func settingsLoaded() async {
        if loading == nil {
            loading = Task { settingsCache = await vault.load(movingFrom: oldSettingsFolder) }
        }
        await loading?.value
    }

    // MARK: - Dispatch host -> plugins

    public func dispatchKey(eventName: String = "keyDown", deviceId: String, pageId: String, keyId: String,
                            pluginId: String, actionId: String, params: [String: JSONValue]) {
        send([
            "event": .string(eventName),
            "deviceId": .string(deviceId),
            "pageId": .string(pageId),
            "keyId": .string(keyId),
            "pluginId": .string(pluginId),
            "actionId": .string(actionId),
            "params": .object(params),
        ], to: pluginId)
    }

    public func dispatchEncoder(deviceId: String, pageId: String, keyId: String, pluginId: String, actionId: String,
                                delta: Int, layer: Int, pressed: Bool, params: [String: JSONValue]) {
        send([
            "event": .string("encoder"),
            "deviceId": .string(deviceId),
            "pageId": .string(pageId),
            "keyId": .string(keyId),
            "pluginId": .string(pluginId),
            "actionId": .string(actionId),
            "delta": .number(Double(delta)),
            "layer": .number(Double(layer)),
            "pressed": .bool(pressed),
            "params": .object(params),
        ], to: pluginId)
    }

    /// Answers a request the panel showed. The plugin ignores an answer to a request that has gone meanwhile.
    public func answer(_ request: PluginRequest, allow: Bool) {
        // Shown once: the plugin sends what waits next.
        requests.set(nil, for: request.pluginId)
        send([
            "event": .string("answerRequest"),
            "pluginId": .string(request.pluginId),
            "requestId": .string(request.requestId),
            "verdict": .string(allow ? "allow" : "deny"),
        ], to: request.pluginId)
    }

    private func send(_ payload: JSONValue, to pluginId: String) {
        for session in sessions.values where session.ready && session.pluginIds.contains(pluginId) {
            session.sendText(payload.text())
        }
    }

    // MARK: - Incoming plugin messages

    /// Digests compare in constant time, strings do not.
    private func isToken(_ given: String) -> Bool {
        SHA256.hash(data: Data(given.utf8)) == SHA256.hash(data: Data(token.utf8))
    }

    private func register(_ session: PluginSocket, _ message: [String: JSONValue]) {
        guard !session.authenticated, let given = message["token"]?.stringValue, isToken(given) else {
            Self.log.warning("plugin connection refused: wrong token or second register")
            session.close()
            return
        }
        // A plugin id belongs to the connection that announced it first, or another one could ask for its settings.
        var taken = Set(sessions.values.flatMap(\.pluginIds))
        if case .array(let list)? = message["plugins"] {
            for manifest in list.prefix(64) {
                guard let id = manifest["id"]?.stringValue, Self.isValidPluginId(id), taken.insert(id).inserted else {
                    Self.log.warning("plugin ignored: its id is invalid or taken")
                    continue
                }
                session.pluginIds.insert(id)
                session.manifests.append(manifest)
            }
        }
        session.authenticated = true
        session.liftMessageLimit()
        Task {
            await settingsLoaded()
            guard sessions[session.id] === session else { return }
            let settings = settingsCache.filter { session.pluginIds.contains($0.key) }.mapValues(JSONValue.object)
            let devices = registry.devices.map { d -> JSONValue in ["deviceId": .string(d.id), "name": .string(d.id)] }
            session.sendText(JSONValue.object([
                "event": .string("registered"),
                "language": .string(language),
                "features": .array(questions == nil ? [] : [.string("questions")]),
                "devices": .array(devices),
                "settings": .object(settings),
            ]).text())
            session.ready = true
            onRegistered?()
        }
    }

    private func handle(_ text: String, from sessionId: UUID) {
        guard let session = sessions[sessionId] else { return }
        let obj = (try? JSONValue.parse(text))?.objectValue ?? [:]
        let event = obj["event"]?.stringValue
        if event == "register" { return register(session, obj) }
        guard session.authenticated else { return session.close() }

        switch event {
        case "setTile":
            guard let deviceId = obj["deviceId"]?.stringValue,
                  let pageId = obj["pageId"]?.stringValue,
                  let keyId = obj["keyId"]?.stringValue
            else { return }
            let update = DPTileUpdate.with {
                $0.pageID = pageId
                $0.keyID = keyId
                if let s = obj["label"]?.stringValue { $0.label = s.prefix(utf8Bytes: LayoutDocument.Limits.maxTextBytes) }
                if let s = obj["iconId"]?.stringValue { $0.iconID = s.prefix(utf8Bytes: LayoutDocument.Limits.maxIdBytes) }
                if let c = obj["bgColor"]?.integer(UInt32.self) { $0.bgColor = c }
                if let s = obj["valueText"]?.stringValue { $0.valueText = s.prefix(utf8Bytes: 31) }
                if case .number(let p)? = obj["progress"] { $0.progress = Float(max(0, min(1, p))) }
                if let b = obj["toggleState"]?.boolValue { $0.toggleState = b }
            }
            _ = try? registry.send(.tileUpdate(update), to: deviceId)

        case "switchPage":
            guard let deviceId = obj["deviceId"]?.stringValue,
                  let pageId = obj["pageId"]?.stringValue
            else { return }
            let ap = DPActivePage.with { $0.pageID = pageId }
            _ = try? registry.send(.activePage(ap), to: deviceId)

        case "holdPage":
            guard let deviceId = obj["deviceId"]?.stringValue else { return }
            onHoldPage?(session.id, deviceId, obj["pageId"]?.stringValue)

        case "saveSettings":
            guard let pluginId = obj["pluginId"]?.stringValue,
                  let settings = obj["settings"]?.objectValue, session.pluginIds.contains(pluginId)
            else { return }
            Task {
                do {
                    try await saveSettings(settings, for: pluginId)
                } catch {
                    Self.log.error("settings of \(pluginId, privacy: .public) not saved: \(error, privacy: .public)")
                }
            }

        case "request":
            guard let pluginId = obj["pluginId"]?.stringValue, session.pluginIds.contains(pluginId) else { return }
            let request = obj["request"]?.objectValue.flatMap { PluginRequest(pluginId: pluginId, json: $0, now: .now) }
            requests.set(request, for: pluginId)

        case "questions":
            guard let pluginId = obj["pluginId"]?.stringValue, session.pluginIds.contains(pluginId), pluginId == Self.claudePlugin,
                  case .array(let list)? = obj["questions"]
            else { return }
            questions?.set(list.prefix(32).compactMap(ClaudeQuestion.init(json:)))

        case "openQuestion":
            guard let pluginId = obj["pluginId"]?.stringValue, session.pluginIds.contains(pluginId), pluginId == Self.claudePlugin,
                  let deviceId = obj["deviceId"]?.stringValue
            else { return }
            Task { await questions?.open(on: deviceId) }

        default:
            break
        }
    }

    /// The only plugin whose questions the app answers in Claude's window.
    private static let claudePlugin = "claude-code"

    private func accept(_ conn: NWConnection) {
        let waiting = sessions.values.filter { !$0.authenticated }.count
        guard waiting < limits.maxUnregistered else {
            Self.log.warning("plugin connection refused: \(waiting) others have not registered yet")
            return conn.cancel()
        }
        let id = UUID()
        connections += 1
        let socket = PluginSocket(id: id, order: connections, connection: conn, maxMessageBytes: limits.maxRegisterBytes, onText: { [weak self] text in
            Task { @MainActor [weak self] in
                self?.handle(text, from: id)
            }
        }, onClosed: { [weak self] in
            Task { @MainActor [weak self] in
                // Nobody is left to answer what its plugins asked.
                if let gone = self?.sessions[id] {
                    self?.requests.remove(pluginIds: gone.pluginIds)
                    if gone.pluginIds.contains(Self.claudePlugin) { self?.questions?.set([]) }
                }
                self?.onHoldPage?(id, nil, nil)
                self?.sessions[id] = nil
            }
        })
        sessions[id] = socket
        socket.start()
        Task { [weak socket, timeout = limits.registerTimeout] in
            try? await Task.sleep(for: timeout)
            guard let socket, !socket.authenticated else { return }
            Self.log.warning("plugin connection closed: not registered in time")
            socket.close()
        }
    }
}

extension String {
    /// The start of the string that fits into `limit` UTF-8 bytes, cut between characters. The deck's fields are limited in
    /// bytes (`proto/deckpult.options`), and it drops a message with a longer one; a Cyrillic letter takes two.
    func prefix(utf8Bytes limit: Int) -> String {
        var room = limit
        return String(prefix { character in
            room -= character.utf8.count
            return room >= 0
        })
    }
}

/// Minimal RFC 6455 server-side text-frame WebSocket connection on `NWConnection` (loopback plugin bridge only).
private final class PluginSocket: @unchecked Sendable {
    let id: UUID
    /// Connections in the order they came.
    let order: Int
    private let conn: NWConnection
    private let queue = DispatchQueue(label: "org.deckpult.plugins.conn")
    private let onText: @Sendable (String) -> Void
    private let onClosed: @Sendable () -> Void
    private var buffer = Data()
    private var upgraded = false
    private var closed = false
    private var maxMessageBytes: Int
    // Main actor only, written by the hub.
    var authenticated = false
    /// `registered` was sent; events before it would reach plugins that have not started.
    var ready = false
    var pluginIds: Set<String> = []
    var manifests: [JSONValue] = []

    init(id: UUID, order: Int, connection: NWConnection, maxMessageBytes: Int, onText: @escaping @Sendable (String) -> Void,
         onClosed: @escaping @Sendable () -> Void) {
        self.id = id
        self.order = order
        self.conn = connection
        self.maxMessageBytes = maxMessageBytes
        self.onText = onText
        self.onClosed = onClosed
    }

    func start() {
        conn.stateUpdateHandler = { [weak self] state in
            if case .failed = state { self?.close() }
            if case .cancelled = state { self?.close() }
        }
        conn.start(queue: queue)
        receiveLoop()
    }

    func liftMessageLimit() {
        queue.async { self.maxMessageBytes = 4 * 1024 * 1024 }
    }

    func close() {
        queue.async { [weak self] in
            guard let self, !self.closed else { return }
            self.closed = true
            self.conn.cancel()
            self.onClosed()
        }
    }

    func sendText(_ text: String) {
        let payload = Data(text.utf8)
        var frame = Data([0x81]) // FIN + text opcode
        if payload.count < 126 {
            frame.append(UInt8(payload.count))
        } else if payload.count < 65536 {
            frame.append(126)
            frame.append(UInt8((payload.count >> 8) & 0xff))
            frame.append(UInt8(payload.count & 0xff))
        } else {
            frame.append(127)
            let len = UInt64(payload.count)
            for shift in stride(from: 56, through: 0, by: -8) {
                frame.append(UInt8((len >> shift) & 0xff))
            }
        }
        frame.append(payload)
        let outFrame = frame
        queue.async { [weak self] in
            guard let self, !self.closed, self.upgraded else { return }
            self.conn.send(content: outFrame, completion: .idempotent)
        }
    }

    private func receiveLoop() {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] data, _, isComplete, error in
            guard let self else { return }
            if let data, !data.isEmpty {
                self.buffer.append(data)
                self.drain()
            }
            if isComplete || error != nil {
                self.close()
            } else if !self.closed {
                self.receiveLoop()
            }
        }
    }

    private func drain() {
        if !upgraded {
            guard let range = buffer.range(of: Data("\r\n\r\n".utf8)) else {
                if buffer.count > 16 * 1024 { close() }
                return
            }
            let headerData = buffer.subdata(in: 0..<range.lowerBound)
            buffer.removeSubrange(0..<range.upperBound)
            let headerStr = String(decoding: headerData, as: UTF8.self)
            var key: String?
            for line in headerStr.split(separator: "\r\n") {
                // Browsers always name the page's origin; plugins are no web pages.
                if line.lowercased().hasPrefix("origin:") { return close() }
                if line.lowercased().hasPrefix("sec-websocket-key:") {
                    key = line.dropFirst("sec-websocket-key:".count).trimmingCharacters(in: .whitespaces)
                }
            }
            guard let key else {
                close()
                return
            }
            let magic = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
            let digest = Insecure.SHA1.hash(data: Data(magic.utf8))
            let accept = Data(digest).base64EncodedString()
            let response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: \(accept)\r\n\r\n"
            upgraded = true
            conn.send(content: Data(response.utf8), completion: .idempotent)
        }

        // Parse RFC 6455 client-to-server frames (masked).
        while buffer.count >= 2 {
            let b0 = buffer[buffer.startIndex]
            let b1 = buffer[buffer.startIndex + 1]
            let opcode = b0 & 0x0f
            let masked = (b1 & 0x80) != 0
            var payloadLen = Int(b1 & 0x7f)
            var offset = 2
            if payloadLen == 126 {
                guard buffer.count >= 4 else { return }
                payloadLen = (Int(buffer[buffer.startIndex + 2]) << 8) | Int(buffer[buffer.startIndex + 3])
                offset = 4
            } else if payloadLen == 127 {
                guard buffer.count >= 10 else { return }
                var n: UInt64 = 0
                for i in 0..<8 { n = (n << 8) | UInt64(buffer[buffer.startIndex + 2 + i]) }
                payloadLen = Int(clamping: n)
                offset = 10
            }
            guard payloadLen <= maxMessageBytes else { return close() }
            let maskLen = masked ? 4 : 0
            guard buffer.count >= offset + maskLen + payloadLen else { return }
            var payload = Data(buffer.subdata(in: (offset + maskLen)..<(offset + maskLen + payloadLen)))
            if masked {
                let mask = Array(buffer.subdata(in: offset..<(offset + 4)))
                for i in 0..<payload.count { payload[i] ^= mask[i & 3] }
            }
            buffer.removeSubrange(0..<(offset + maskLen + payloadLen))

            if opcode == 0x08 { // close
                close()
                return
            } else if opcode == 0x09 { // ping -> pong
                var pong = Data([0x8a, UInt8(min(125, payload.count))])
                pong.append(payload.prefix(125))
                conn.send(content: pong, completion: .idempotent)
            } else if opcode == 0x01 { // text
                onText(String(decoding: payload, as: UTF8.self))
            }
        }
    }
}
