import CryptoKit
import DeckPultLink
import DeckPultProtocol
import Foundation
import Network
import os

/// Loopback-only (`127.0.0.1`) WebSocket server bridging the shared `plugin-host` (and third-party plugin executables)
/// to connected DeckPult devices (D-060, D-061).
///
/// Security: binds strictly to `127.0.0.1`, requires a per-session random 256-bit `token` in the first `register`
/// message, and stores plugin settings only on this computer under `<root>/plugins/<pluginId>.json` (D-030).
@MainActor
public final class PluginHub {
    public let storeRoot: URL
    public let token: String
    public private(set) var port: UInt16 = 0
    public private(set) var manifests: [JSONValue] = []
    public private(set) var connectedClients = 0

    private let registry: DeviceRegistry
    private let pluginsDir: URL
    private let fileManager = FileManager.default
    private var listener: NWListener?
    private var sessions: [UUID: PluginSocket] = [:]
    private var settingsCache: [String: [String: JSONValue]] = [:]
    private let onRegistered: (@MainActor () -> Void)?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "plugins")

    public init(storeRoot: URL, registry: DeviceRegistry, onRegistered: (@MainActor () -> Void)? = nil) {
        self.storeRoot = storeRoot
        self.pluginsDir = storeRoot.appending(path: "plugins", directoryHint: .isDirectory)
        self.registry = registry
        self.onRegistered = onRegistered
        var bytes = [UInt8](repeating: 0, count: 32)
        _ = SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes)
        self.token = bytes.map { String(format: "%02x", $0) }.joined()
        self.settingsCache = loadAllSettings()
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
        connectedClients = 0
        port = 0
    }

    // MARK: - Settings persistence

    public static func isValidPluginId(_ id: String) -> Bool {
        let bytes = Array(id.utf8)
        guard (1...48).contains(bytes.count) else { return false }
        return bytes.allSatisfy {
            (0x30...0x39).contains($0) || (0x41...0x5A).contains($0) || (0x61...0x7A).contains($0)
                || $0 == UInt8(ascii: "-") || $0 == UInt8(ascii: "_") || $0 == UInt8(ascii: ".")
        }
    }

    public func settings(for pluginId: String) -> [String: JSONValue] {
        settingsCache[pluginId] ?? [:]
    }

    public func saveSettings(_ settings: [String: JSONValue], for pluginId: String) throws(DocumentStore.StoreError) {
        guard Self.isValidPluginId(pluginId) else { throw .badId }
        do {
            try fileManager.createDirectory(at: pluginsDir, withIntermediateDirectories: true)
            let url = pluginsDir.appending(path: "\(pluginId).json", directoryHint: .notDirectory)
            let data = JSONValue.object(settings).encoded()
            let tmp = pluginsDir.appending(path: ".\(pluginId).\(UUID().uuidString).tmp", directoryHint: .notDirectory)
            try data.write(to: tmp, options: .withoutOverwriting)
            _ = try fileManager.replaceItemAt(url, withItemAt: tmp)
        } catch {
            throw .io("cannot save plugin settings: \(error)")
        }
        settingsCache[pluginId] = settings
        broadcast([
            "event": .string("settingsChanged"),
            "pluginId": .string(pluginId),
            "settings": .object(settings),
        ])
    }

    private func loadAllSettings() -> [String: [String: JSONValue]] {
        var out: [String: [String: JSONValue]] = [:]
        guard let names = try? fileManager.contentsOfDirectory(atPath: pluginsDir.path) else { return out }
        for name in names where name.hasSuffix(".json") {
            let id = String(name.dropLast(5))
            guard Self.isValidPluginId(id) else { continue }
            let url = pluginsDir.appending(path: name, directoryHint: .notDirectory)
            if let data = try? Data(contentsOf: url),
               let parsed = try? JSONValue.parse(data),
               let obj = parsed.objectValue {
                out[id] = obj
            }
        }
        return out
    }

    // MARK: - Dispatch host -> plugins

    public func dispatchKey(eventName: String = "keyDown", deviceId: String, pageId: String, keyId: String,
                            pluginId: String, actionId: String, params: [String: JSONValue]) {
        broadcast([
            "event": .string(eventName),
            "deviceId": .string(deviceId),
            "pageId": .string(pageId),
            "keyId": .string(keyId),
            "pluginId": .string(pluginId),
            "actionId": .string(actionId),
            "params": .object(params),
        ])
    }

    public func dispatchEncoder(deviceId: String, pageId: String, keyId: String, pluginId: String, actionId: String,
                                delta: Int, layer: Int, pressed: Bool, params: [String: JSONValue]) {
        broadcast([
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
        ])
    }

    private func broadcast(_ payload: JSONValue) {
        let text = String(decoding: payload.encoded(), as: UTF8.self)
        for session in sessions.values where session.authenticated {
            session.sendText(text)
        }
    }

    // MARK: - Incoming plugin messages

    /// Exposed internally so tests can drive plugin messages directly without sockets as well.
    public func handlePluginMessage(_ text: String, from sessionId: UUID? = nil) {
        guard let parsed = try? JSONValue.parse(text), let obj = parsed.objectValue,
              let event = obj["event"]?.stringValue
        else { return }

        if event == "register" {
            guard obj["token"]?.stringValue == token else {
                Self.log.warning("plugin rejected: invalid token")
                if let sessionId { sessions[sessionId]?.close() }
                return
            }
            if case .array(let list)? = obj["plugins"] {
                manifests = list
            }
            if let sessionId, let session = sessions[sessionId] {
                session.authenticated = true
                connectedClients = sessions.values.filter(\.authenticated).count
                var allSettings: [String: JSONValue] = [:]
                for (k, v) in settingsCache { allSettings[k] = .object(v) }
                let devices = registry.devices.map { d -> JSONValue in
                    ["deviceId": .string(d.id), "name": .string(d.id)]
                }
                let reply: JSONValue = [
                    "event": .string("registered"),
                    "devices": .array(devices),
                    "settings": .object(allSettings),
                ]
                session.sendText(String(decoding: reply.encoded(), as: UTF8.self))
                onRegistered?()
            }
            return
        }

        if let sessionId, sessions[sessionId]?.authenticated != true {
            sessions[sessionId]?.close()
            return
        }

        switch event {
        case "setTile":
            guard let deviceId = obj["deviceId"]?.stringValue,
                  let pageId = obj["pageId"]?.stringValue,
                  let keyId = obj["keyId"]?.stringValue
            else { return }
            let update = DPTileUpdate.with {
                $0.pageID = pageId
                $0.keyID = keyId
                if let s = obj["label"]?.stringValue { $0.label = String(s.prefix(47)) }
                if let s = obj["iconId"]?.stringValue { $0.iconID = String(s.prefix(23)) }
                if let c = obj["bgColor"]?.integer(UInt32.self) { $0.bgColor = c }
                if let s = obj["valueText"]?.stringValue { $0.valueText = String(s.prefix(31)) }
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

        case "saveSettings":
            guard let pluginId = obj["pluginId"]?.stringValue,
                  let settings = obj["settings"]?.objectValue
            else { return }
            try? saveSettings(settings, for: pluginId)

        default:
            break
        }
    }

    private func accept(_ conn: NWConnection) {
        let id = UUID()
        let socket = PluginSocket(id: id, connection: conn, onText: { [weak self] text in
            Task { @MainActor [weak self] in
                self?.handlePluginMessage(text, from: id)
            }
        }, onClosed: { [weak self] in
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.sessions.removeValue(forKey: id)
                self.connectedClients = self.sessions.values.filter(\.authenticated).count
            }
        })
        sessions[id] = socket
        socket.start()
    }
}

/// Minimal RFC 6455 server-side text-frame WebSocket connection on `NWConnection` (loopback plugin bridge only).
private final class PluginSocket: @unchecked Sendable {
    let id: UUID
    private let conn: NWConnection
    private let queue = DispatchQueue(label: "org.deckpult.plugins.conn")
    private let onText: @Sendable (String) -> Void
    private let onClosed: @Sendable () -> Void
    private var buffer = Data()
    private var upgraded = false
    private var closed = false
    var authenticated = false

    init(id: UUID, connection: NWConnection, onText: @escaping @Sendable (String) -> Void,
         onClosed: @escaping @Sendable () -> Void) {
        self.id = id
        self.conn = connection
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
            guard let range = buffer.range(of: Data("\r\n\r\n".utf8)) else { return }
            let headerData = buffer.subdata(in: 0..<range.lowerBound)
            buffer.removeSubrange(0..<range.upperBound)
            let headerStr = String(decoding: headerData, as: UTF8.self)
            var key: String?
            for line in headerStr.split(separator: "\r\n") {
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
                guard n <= 4 * 1024 * 1024 else { close(); return }
                payloadLen = Int(n)
                offset = 10
            }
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
