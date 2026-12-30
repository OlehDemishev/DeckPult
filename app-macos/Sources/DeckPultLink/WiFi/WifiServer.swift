import DeckPultProtocol
import Foundation
import Network
import SwiftProtobuf
import os

/// The WebSocket server decks connect to over Wi-Fi (docs/LINK.md, "Wi-Fi"; D-024, D-026).
///
/// Plain TCP from Network.framework; the HTTP upgrade and the WebSocket frames are handled by `WebSocketUpgrade` and
/// `WebSocketFrameParser` so that the path and the `Origin` header can be checked. Every link is encrypted: there is
/// no unencrypted mode. All state lives on one serial queue.
public final class WifiServer: @unchecked Sendable {
    public struct Configuration: Sendable {
        /// Ports to try in order; 0 means any free port.
        public var ports: [UInt16]
        /// Listen on 127.0.0.1 only (tests).
        public var loopbackOnly: Bool
        /// Advertise `_deckpult._tcp` with TXT `id=<host_id>` over Bonjour.
        public var advertise: Bool
        /// A connection must authenticate within this time.
        public var authTimeout: Duration
        /// At most this many connections may be unauthenticated at once; more are refused.
        public var maxUnauthenticated: Int
        /// The page of the web deck, handed out on the same port; nil: none, and no web page may connect.
        public var webDeck: WebDeckFiles?

        public init(ports: [UInt16] = [WifiServer.defaultPort, 0], loopbackOnly: Bool = false, advertise: Bool = true,
                    authTimeout: Duration = .seconds(5), maxUnauthenticated: Int = 8, webDeck: WebDeckFiles? = nil) {
            self.ports = ports
            self.loopbackOnly = loopbackOnly
            self.advertise = advertise
            self.authTimeout = authTimeout
            self.maxUnauthenticated = maxUnauthenticated
            self.webDeck = webDeck
        }
    }

    public static let defaultPort: UInt16 = 47_800
    public static let serviceType = "_deckpult._tcp"

    /// Looks up a deck's link key; nil for an unknown deck.
    public typealias KeyLookup = @Sendable (String) async -> Data?
    /// Receives each authenticated link (on the server's queue).
    public typealias LinkHandler = @Sendable (WifiConnection, AsyncStream<ChannelEvent>) -> Void

    private let configuration: Configuration
    private let hostId: String
    private let keyLookup: KeyLookup
    private let onLink: LinkHandler
    private let onFailure: @Sendable () -> Void
    let queue = DispatchQueue(label: "org.deckpult.wifi")

    private var listener: NWListener?
    private var connections: [ObjectIdentifier: WifiConnection] = [:]
    private var stopped = false

    /// - Parameter onFailure: the listener died after it had started (for example the network stack restarted). The
    ///   server is then stopped for good; start a new one.
    public init(configuration: Configuration, hostId: String, keyLookup: @escaping KeyLookup,
                onFailure: @escaping @Sendable () -> Void = {}, onLink: @escaping LinkHandler) {
        self.configuration = configuration
        self.hostId = hostId
        self.keyLookup = keyLookup
        self.onLink = onLink
        self.onFailure = onFailure
    }

    public enum StartError: Error, Sendable {
        case noPort(NWError?)
    }

    /// Starts listening on the first port of the configuration that is free. Returns the port.
    public func start() async throws -> UInt16 {
        var lastError: NWError?
        for port in configuration.ports {
            do {
                let actual = try await listen(on: port)
                Log.wifi.info("listening on port \(actual)\(self.configuration.advertise ? " with Bonjour" : "", privacy: .public)")
                return actual
            } catch let error as NWError {
                Log.wifi.notice("port \(port) unavailable: \(String(describing: error), privacy: .public)")
                lastError = error
            }
        }
        throw StartError.noPort(lastError)
    }

    /// Stops listening and drops every connection.
    public func stop() {
        queue.async { [self] in
            stopped = true
            listener?.cancel()
            listener = nil
            for connection in connections.values { connection.closeOnQueue(.local) }
            connections.removeAll()
        }
        Log.wifi.info("listener stopped")
    }

    /// Unauthenticated connections right now (for tests).
    public var unauthenticatedCount: Int {
        queue.sync { connections.values.filter { !$0.isAuthenticated }.count }
    }

    // MARK: - Listener

    private func listen(on port: UInt16) async throws -> UInt16 {
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        let parameters = NWParameters(tls: nil, tcp: tcp)
        parameters.includePeerToPeer = false
        parameters.allowLocalEndpointReuse = false
        let nwPort = NWEndpoint.Port(rawValue: port) ?? .any
        if configuration.loopbackOnly {
            parameters.requiredLocalEndpoint = .hostPort(host: .ipv4(.loopback), port: nwPort)
        }
        let listener = configuration.loopbackOnly
            ? try NWListener(using: parameters)
            : try NWListener(using: parameters, on: nwPort)
        if configuration.advertise {
            let txt = NWTXTRecord(["id": hostId])
            listener.service = NWListener.Service(type: Self.serviceType, txtRecord: txt)
        }
        listener.newConnectionHandler = { [weak self] connection in self?.accept(connection) }

        return try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<UInt16, Error>) in
            let resumed = OSAllocatedUnfairLock(initialState: false)
            let first: @Sendable () -> Bool = { resumed.withLock { done in defer { done = true }; return !done } }
            listener.stateUpdateHandler = { [weak self] state in
                switch state {
                case .ready:
                    guard first() else { return }
                    self?.listener = listener
                    continuation.resume(returning: listener.port?.rawValue ?? port)
                case .failed(let error), .waiting(let error):
                    if first() {
                        listener.cancel()
                        continuation.resume(throwing: error)
                    } else {
                        Log.wifi.error("listener failed: \(String(describing: error), privacy: .public)")
                        if case .failed = state { self?.listenerDied() }
                    }
                default:
                    break
                }
            }
            listener.start(queue: queue)
        }
    }

    private func listenerDied() {
        guard !stopped else { return }
        stop()
        onFailure()
    }

    private func accept(_ connection: NWConnection) {
        dispatchPrecondition(condition: .onQueue(queue))
        guard !stopped else { return connection.cancel() }
        let pending = connections.values.filter { !$0.isAuthenticated }.count
        guard pending < configuration.maxUnauthenticated else {
            Log.wifi.notice("refused a connection: \(pending) unauthenticated connections already")
            connection.cancel()
            return
        }
        let wrapped = WifiConnection(
            connection: connection, queue: queue, authTimeout: configuration.authTimeout, webDeck: configuration.webDeck,
            keyLookup: keyLookup,
            onAuthenticated: { [onLink] connection, events in onLink(connection, events) },
            onEnded: { [weak self] connection in self?.connections[ObjectIdentifier(connection)] = nil })
        connections[ObjectIdentifier(wrapped)] = wrapped
        wrapped.start()
    }
}

/// One deck's TCP connection: HTTP upgrade, DPW1 handshake, then encrypted envelopes. Lives on the server's queue.
public final class WifiConnection: LinkChannel, @unchecked Sendable {
    public let kind = LinkKind.wifi
    public let name: String

    private enum Phase {
        case http(Data)
        case awaitingDeckHello
        case lookingUpKey
        case awaitingFirstPacket(deviceId: String, channel: SecureChannel)
        case open(deviceId: String, channel: SecureChannel)
        /// Unknown deck: it got a normal host hello and is dropped at its first packet, so nobody learns which decks
        /// have a key.
        case unknownDevice(deviceId: String)
        /// The HTTP request was refused, or was for a file; the connection closes once the answer is out.
        case answered
        case closed
    }

    private let connection: NWConnection
    private let queue: DispatchQueue
    private let authTimeout: Duration
    private let webDeck: WebDeckFiles?
    private let keyLookup: WifiServer.KeyLookup
    private let onAuthenticated: @Sendable (WifiConnection, AsyncStream<ChannelEvent>) -> Void
    private let onEnded: (WifiConnection) -> Void
    private var phase: Phase = .http(Data())
    private var parser = WebSocketFrameParser(maxMessageSize: LinkLimits.maxWifiPacket)
    private var events: AsyncStream<ChannelEvent>.Continuation?
    private var authTimer: DispatchWorkItem?

    init(connection: NWConnection, queue: DispatchQueue, authTimeout: Duration, webDeck: WebDeckFiles?,
         keyLookup: @escaping WifiServer.KeyLookup,
         onAuthenticated: @escaping @Sendable (WifiConnection, AsyncStream<ChannelEvent>) -> Void,
         onEnded: @escaping (WifiConnection) -> Void) {
        self.connection = connection
        self.queue = queue
        self.authTimeout = authTimeout
        self.webDeck = webDeck
        self.keyLookup = keyLookup
        self.onAuthenticated = onAuthenticated
        self.onEnded = onEnded
        self.name = "wifi \(connection.endpoint.debugDescription)"
    }

    var isAuthenticated: Bool {
        if case .open = phase { true } else { false }
    }

    /// The deck, once it authenticated. On the server's queue only.
    var deviceId: String? {
        if case .open(let deviceId, _) = phase { deviceId } else { nil }
    }

    func start() {
        connection.stateUpdateHandler = { [weak self] state in
            switch state {
            case .failed, .cancelled: self?.closeOnQueue(.transportClosed)
            default: break
            }
        }
        let timer = DispatchWorkItem { [weak self] in
            guard let self, !self.isAuthenticated else { return }
            Log.wifi.notice("\(self.name, privacy: .public): not authenticated in time")
            self.closeOnQueue(.protocolViolation)
        }
        authTimer = timer
        queue.asyncAfter(deadline: .now() + authTimeout.timeInterval, execute: timer)
        connection.start(queue: queue)
        receive()
    }

    // MARK: LinkChannel

    public func send(_ envelope: Data) {
        queue.async { [self] in
            guard case .open(let deviceId, var channel) = phase else { return }
            guard let packet = try? channel.outgoing.seal(envelope) else {
                Log.wifi.error("\(self.name, privacy: .public): envelope too large, dropped")
                return
            }
            phase = .open(deviceId: deviceId, channel: channel)
            write(WebSocketFrame.binary(packet))
        }
    }

    public func close(_ reason: CloseReason) {
        queue.async { [self] in closeOnQueue(reason) }
    }

    // MARK: Receiving

    private func receive() {
        connection.receive(minimumIncompleteLength: 1, maximumLength: 64 * 1024) { [weak self] data, _, isComplete, error in
            guard let self else { return }
            if let data, !data.isEmpty { self.consume(data) }
            switch self.phase {
            case .closed, .answered: return
            default: break
            }
            if isComplete || error != nil {
                self.closeOnQueue(.transportClosed)
            } else {
                self.receive()
            }
        }
    }

    private func consume(_ data: Data) {
        if case .http(var request) = phase {
            request.append(data)
            switch WebSocketUpgrade.evaluate(request, webDeck: webDeck != nil) {
            case .incomplete:
                phase = .http(request)
                return
            case .reject(let rejection):
                Log.wifi.notice("\(self.name, privacy: .public): refused request (\(String(describing: rejection), privacy: .public))")
                return answer(rejection.response)
            case .page(let path):
                return answer(webDeck?.response(path: path) ?? WebSocketUpgrade.Rejection.wrongPath.response)
            case .accept(let response, let consumed):
                write(response)
                phase = .awaitingDeckHello
                let rest = request.dropFirst(consumed)
                if rest.isEmpty { return }
                return feedFrames(Data(rest))
            }
        }
        feedFrames(data)
    }

    /// The whole answer to a plain HTTP request, then the end of the connection.
    private func answer(_ response: Data) {
        phase = .answered
        connection.send(content: response, contentContext: .finalMessage, isComplete: true, completion: .contentProcessed { [weak self] _ in
            self?.closeOnQueue(.protocolViolation)
        })
    }

    private func feedFrames(_ data: Data) {
        let messages: [WebSocketFrameParser.Message]
        do {
            messages = try parser.feed(data)
        } catch {
            Log.wifi.notice("\(self.name, privacy: .public): bad WebSocket frame (\(String(describing: error), privacy: .public))")
            return closeOnQueue(.protocolViolation)
        }
        for message in messages {
            guard !isEnded else { return }
            switch message {
            case .binary(let payload): handlePacket(payload)
            case .ping(let payload): write(WebSocketFrame.pong(payload))
            case .pong: break
            case .text: closeOnQueue(.protocolViolation)
            case .close: closeOnQueue(.transportClosed)
            }
        }
    }

    private func handlePacket(_ packet: Data) {
        switch phase {
        case .awaitingDeckHello:
            guard let hello = WifiHandshake.parseDeckHello(packet) else { return fail("bad deck hello") }
            phase = .lookingUpKey
            let lookup = keyLookup
            Task { [weak self] in
                let key = await lookup(hello.deviceId)
                guard let self else { return }
                self.queue.async { self.continueHandshake(hello, key: key) }
            }
        case .awaitingFirstPacket(let deviceId, var channel):
            guard let plain = try? channel.incoming.open(packet),
                  let envelope = try? DPEnvelope(serializedBytes: plain),
                  case .hello(let hello) = envelope.body, hello.deviceID == deviceId
            else { return fail("first packet is not a valid Hello") }
            authTimer?.cancel()
            authTimer = nil
            phase = .open(deviceId: deviceId, channel: channel)
            Log.wifi.info("\(self.name, privacy: .public) authenticated as \(deviceId, privacy: .public)")
            let (stream, continuation) = AsyncStream.makeStream(of: ChannelEvent.self)
            events = continuation
            continuation.yield(.envelope(plain))
            onAuthenticated(self, stream)
        case .open(let deviceId, var channel):
            guard let plain = try? channel.incoming.open(packet) else { return fail("undecryptable packet") }
            phase = .open(deviceId: deviceId, channel: channel)
            events?.yield(.envelope(plain))
        case .unknownDevice(let deviceId):
            fail("unknown device \(deviceId)")
        case .lookingUpKey:
            fail("packet before the host hello")
        case .http, .answered, .closed:
            break
        }
    }

    private func continueHandshake(_ hello: WifiHandshake.DeckHello, key: Data?) {
        guard case .lookingUpKey = phase else { return }
        let hostNonce = WifiHandshake.randomNonce()
        if let key {
            phase = .awaitingFirstPacket(
                deviceId: hello.deviceId,
                channel: .host(linkKey: key, deckNonce: hello.nonce, hostNonce: hostNonce, deviceId: hello.deviceId))
        } else {
            phase = .unknownDevice(deviceId: hello.deviceId)
        }
        write(WebSocketFrame.binary(WifiHandshake.hostHello(nonce: hostNonce)))
    }

    /// Ends the connection without telling the deck why (docs/LINK.md).
    private func fail(_ why: String) {
        Log.wifi.notice("\(self.name, privacy: .public): \(why, privacy: .public)")
        closeOnQueue(.protocolViolation)
    }

    private func write(_ data: Data) {
        connection.send(content: data, completion: .contentProcessed { [weak self] error in
            if error != nil { self?.closeOnQueue(.transportClosed) }
        })
    }

    private var isEnded: Bool {
        switch phase {
        case .closed, .answered: true
        default: false
        }
    }

    func closeOnQueue(_ reason: CloseReason) {
        dispatchPrecondition(condition: .onQueue(queue))
        if case .closed = phase { return }
        phase = .closed
        authTimer?.cancel()
        authTimer = nil
        connection.cancel()
        events?.yield(.closed(reason))
        events?.finish()
        events = nil
        onEnded(self)
    }
}

extension Duration {
    var timeInterval: TimeInterval {
        let (seconds, attoseconds) = components
        return TimeInterval(seconds) + TimeInterval(attoseconds) / 1e18
    }
}
