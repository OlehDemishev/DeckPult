import DeckPultProtocol
import Foundation
import Network
import Testing
import os

@testable import DeckPultLink

/// A WebSocket client built on Network.framework's own WebSocket implementation (independent of the server's code).
final class TestWebSocketClient: @unchecked Sendable {
    let connection: NWConnection
    private let queue = DispatchQueue(label: "test.ws.client")

    init(port: UInt16, path: String = "/deck", headers: [(String, String)] = []) {
        let options = NWProtocolWebSocket.Options()
        options.autoReplyPing = true
        if !headers.isEmpty { options.setAdditionalHeaders(headers) }
        let parameters = NWParameters.tcp
        parameters.defaultProtocolStack.applicationProtocols.insert(options, at: 0)
        connection = NWConnection(to: .url(URL(string: "ws://127.0.0.1:\(port)\(path)")!), using: parameters)
    }

    /// True once the WebSocket handshake succeeded; false if the server refused or closed.
    func connect(timeout: Duration = .seconds(5)) async -> Bool {
        let done = OSAllocatedUnfairLock(initialState: false)
        return await withCheckedContinuation { continuation in
            let finish: @Sendable (Bool) -> Void = { result in
                if done.withLock({ was in defer { was = true }; return !was }) { continuation.resume(returning: result) }
            }
            connection.stateUpdateHandler = { state in
                switch state {
                case .ready: finish(true)
                case .failed, .cancelled, .waiting: finish(false)
                default: break
                }
            }
            connection.start(queue: queue)
            queue.asyncAfter(deadline: .now() + timeout.timeInterval) { finish(false) }
        }
    }

    func send(_ data: Data) async {
        let metadata = NWProtocolWebSocket.Metadata(opcode: .binary)
        let context = NWConnection.ContentContext(identifier: "binary", metadata: [metadata])
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            connection.send(content: data, contentContext: context, isComplete: true,
                            completion: .contentProcessed { _ in continuation.resume() })
        }
    }

    enum Received: Sendable {
        case message(Data)
        case closed
        case timeout
    }

    /// The next binary message, or nil if the connection closed (or nothing came in time).
    func receive(timeout: Duration = .seconds(30)) async -> Data? {
        if case .message(let data) = await next(timeout: timeout) { data } else { nil }
    }

    func next(timeout: Duration) async -> Received {
        let done = OSAllocatedUnfairLock(initialState: false)
        return await withCheckedContinuation { continuation in
            let finish: @Sendable (Received) -> Void = { result in
                if done.withLock({ was in defer { was = true }; return !was }) { continuation.resume(returning: result) }
            }
            connection.receiveMessage { data, _, _, error in
                finish(error == nil && data != nil ? .message(data!) : .closed)
            }
            queue.asyncAfter(deadline: .now() + timeout.timeInterval) { finish(.timeout) }
        }
    }

    /// True if the server closed the connection within the timeout (messages before that are skipped).
    func closedByServer(timeout: Duration = .seconds(30)) async -> Bool {
        let deadline = ContinuousClock.now + timeout
        while ContinuousClock.now < deadline {
            switch await next(timeout: deadline - ContinuousClock.now) {
            case .closed: return true
            case .timeout: return false
            case .message: continue
            }
        }
        return false
    }

    func cancel() { connection.cancel() }
}

/// A deck speaking the DPW1 handshake and encrypted envelopes over `TestWebSocketClient`.
@MainActor
final class WifiTestDeck {
    let client: TestWebSocketClient
    let deviceId: String
    let linkKey: Data
    var channel: SecureChannel?
    private var seq: UInt32 = 0

    init(port: UInt16, deviceId: String, linkKey: Data) {
        client = TestWebSocketClient(port: port)
        self.deviceId = deviceId
        self.linkKey = linkKey
    }

    /// WebSocket + handshake + Hello. Returns the HelloAck, or nil if the server refused at any step.
    func connect() async -> DPHelloAck? {
        guard await client.connect() else { return nil }
        let nonce = WifiHandshake.randomNonce()
        await client.send(WifiHandshake.deckHello(deviceId: deviceId, nonce: nonce))
        guard let reply = await client.receive(), let hostNonce = WifiHandshake.parseHostHello(reply) else { return nil }
        channel = .deck(linkKey: linkKey, deckNonce: nonce, hostNonce: hostNonce, deviceId: deviceId)
        await send(.hello(hello(deviceId, transport: .wifi)))
        return await next()?.helloAck
    }

    func send(_ body: DPEnvelope.OneOf_Body) async {
        seq += 1
        let packet = try! channel!.outgoing.seal(encoded(envelope(seq: seq, body)))
        await client.send(packet)
    }

    func next() async -> DPEnvelope? {
        guard let packet = await client.receive(), var channel else { return nil }
        guard let plain = try? channel.incoming.open(packet) else { return nil }
        self.channel = channel
        return try? DPEnvelope(serializedBytes: plain)
    }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct WifiEndToEndTests {
    let vectors = LinkVectors.shared.wifi
    let registry = DeviceRegistry(identity: testIdentity)
    let store: InMemoryLinkKeyStore
    let server: WifiServer

    /// Connections get far longer to authenticate than any test takes, so that a slow machine does not cut them off.
    init() {
        let store = InMemoryLinkKeyStore(keys: [LinkVectors.shared.wifi.deviceId: Data(hex: LinkVectors.shared.wifi.linkKey)])
        self.store = store
        server = Self.makeServer(store: store, registry: registry, authTimeout: .seconds(120))
    }

    private static func makeServer(
        store: InMemoryLinkKeyStore, registry: DeviceRegistry, authTimeout: Duration
    ) -> WifiServer {
        WifiServer(
            configuration: .init(ports: [0], loopbackOnly: true, advertise: false, authTimeout: authTimeout),
            hostId: testIdentity.hostId,
            keyLookup: { try? store.key(for: $0) },
            onLink: { connection, events in
                Task { @MainActor in registry.adopt(connection, events: events, opening: .deckSendsHello) }
            })
    }

    private func start() async throws -> UInt16 {
        let port = try await server.start()
        #expect(port != 0)
        return port
    }

    @Test func encryptedSessionOverLoopback() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        let ack = try #require(await deck.connect())
        #expect(ack.hostID == testIdentity.hostId)
        #expect(await eventually { registry.devices.first?.links == [.wifi] })

        await deck.send(.ping(.with { $0.timestampMs = 42 }))
        #expect(await deck.next()?.pong.timestampMs == 42)

        try registry.send(.activePage(.with { $0.pageID = "main" }), to: vectors.deviceId)
        #expect(await deck.next()?.activePage.pageID == "main")

        let messages = registry.messages()
        await deck.send(.keyEvent(.with { $0.keyID = "k2"; $0.press = .up }))
        var iterator = messages.makeAsyncIterator()
        #expect(await iterator.next()?.envelope.keyEvent.keyID == "k2")

        deck.client.cancel()
        #expect(await eventually { registry.devices.isEmpty })
    }

    @Test func newConnectionReplacesOlderOne() async throws {
        let port = try await start()
        defer { server.stop() }
        let first = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await first.connect() != nil)
        let second = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await second.connect() != nil)
        #expect(await first.client.closedByServer())
        #expect(registry.devices.first?.links == [.wifi])
    }

    @Test func refusesOriginHeader() async throws {
        let port = try await start()
        defer { server.stop() }
        let client = TestWebSocketClient(port: port, headers: [("Origin", "http://evil.example")])
        #expect(await client.connect() == false)
        client.cancel()
    }

    @Test func refusesOtherPath() async throws {
        let port = try await start()
        defer { server.stop() }
        let client = TestWebSocketClient(port: port, path: "/")
        #expect(await client.connect() == false)
        client.cancel()
    }

    @Test func unknownDeviceIsDropped() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: "dp-ffffffffffff", linkKey: Data(hex: vectors.linkKey))
        // It gets a normal host hello (nobody learns which decks have a key) and is dropped at its first packet.
        #expect(await deck.client.connect())
        await deck.client.send(WifiHandshake.deckHello(deviceId: deck.deviceId, nonce: WifiHandshake.randomNonce()))
        #expect(await deck.client.receive().flatMap(WifiHandshake.parseHostHello) != nil)
        await deck.client.send(Data(count: 40))
        #expect(await deck.client.closedByServer())
        #expect(registry.linkCount == 0)
    }

    @Test func wrongKeyIsDropped() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(repeating: 7, count: 32))
        #expect(await deck.connect() == nil)
        #expect(await deck.client.closedByServer())
        #expect(registry.devices.isEmpty)
    }

    @Test func firstPacketMustBeHelloOfSameDevice() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await deck.client.connect())
        let nonce = WifiHandshake.randomNonce()
        await deck.client.send(WifiHandshake.deckHello(deviceId: vectors.deviceId, nonce: nonce))
        let hostNonce = try #require(await deck.client.receive().flatMap(WifiHandshake.parseHostHello))
        deck.channel = .deck(linkKey: Data(hex: vectors.linkKey), deckNonce: nonce, hostNonce: hostNonce,
                             deviceId: vectors.deviceId)
        await deck.send(.hello(hello("dp-000000000009")))
        #expect(await deck.client.closedByServer())
        #expect(registry.devices.isEmpty)
    }

    @Test func replayedPacketDropsConnection() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await deck.connect() != nil)
        var copy = try #require(deck.channel)
        let packet = try copy.outgoing.seal(encoded(envelope(seq: 2, .ping(DPPing()))))
        await deck.client.send(packet)
        #expect(await deck.next()?.pong != nil)
        await deck.client.send(packet)  // the same packet again
        #expect(await deck.client.closedByServer())
        #expect(await eventually { registry.devices.isEmpty })
    }

    @Test func connectionThatStaysSilentIsDropped() async throws {
        let server = Self.makeServer(store: store, registry: registry, authTimeout: .milliseconds(500))
        let port = try await server.start()
        defer { server.stop() }
        let silent = TestWebSocketClient(port: port)
        #expect(await silent.connect())
        #expect(await silent.closedByServer())
        #expect(await eventually { server.unauthenticatedCount == 0 })
    }

    @Test func unauthenticatedConnectionsAreLimited() async throws {
        let port = try await start()
        defer { server.stop() }
        // Eight silent WebSocket clients fill the unauthenticated slots.
        var silent: [TestWebSocketClient] = []
        for _ in 0..<8 {
            let client = TestWebSocketClient(port: port)
            #expect(await client.connect())
            silent.append(client)
        }
        #expect(server.unauthenticatedCount == 8)
        // A ninth is refused straight away.
        let ninth = TestWebSocketClient(port: port)
        #expect(await ninth.connect(timeout: .seconds(2)) == false)
        #expect(server.unauthenticatedCount == 8)
        // Once they are gone, a real deck gets in again.
        for client in silent { client.cancel() }
        #expect(await eventually { server.unauthenticatedCount == 0 })
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await deck.connect() != nil)
    }

    @Test func oversizedMessageDropsConnection() async throws {
        let port = try await start()
        defer { server.stop() }
        let deck = WifiTestDeck(port: port, deviceId: vectors.deviceId, linkKey: Data(hex: vectors.linkKey))
        #expect(await deck.connect() != nil)
        await deck.client.send(Data(count: LinkLimits.maxWifiPacket + 1))
        #expect(await deck.client.closedByServer())
    }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct WifiServiceTests {
    let store = InMemoryLinkKeyStore()
    let registry = DeviceRegistry(identity: testIdentity, clock: ManualLinkClock(), autoTick: false)
    let service: WifiService

    init() {
        service = WifiService(
            vault: LinkKeyVault(store: store), registry: registry,
            configuration: .init(ports: [0], loopbackOnly: true, advertise: false),
            hostAddress: { "192.168.1.20" })
    }

    @Test func listenerRunsOnlyWhileAKeyExists() async throws {
        await service.refresh()
        #expect(!service.isListening)

        // A deck connected by USB is set up for Wi-Fi.
        let usb = FakeChannel(.usb)
        let id = try #require(registry.adopt(usb, events: usb.events, opening: .hostPings))
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello())))), from: id)
        usb.clearSent()

        try await service.setUp(deviceId: "dp-a1b2c3d4e5f6", ssid: "Home", password: "secret pass")
        let port = try #require(service.port)
        let config = try #require(usb.sent.first?.wifiConfig)
        #expect(config.ssid == "Home")
        #expect(config.password == "secret pass")
        #expect(config.hostID == testIdentity.hostId)
        #expect(config.port == UInt32(port))
        #expect(config.hostAddress == "192.168.1.20")
        #expect(config.linkKey.count == 32)
        #expect(try store.key(for: "dp-a1b2c3d4e5f6") == config.linkKey)

        // Turning Wi-Fi off tells the deck, deletes the key and stops the listener.
        usb.clearSent()
        try await service.turnOff(deviceId: "dp-a1b2c3d4e5f6")
        #expect(usb.sent.first?.wifiConfig.ssid == "")
        #expect(usb.sent.first?.wifiConfig.linkKey.isEmpty == true)
        #expect(try store.deviceIds().isEmpty)
        #expect(!service.isListening)
    }

    @Test func setUpNeedsACable() async throws {
        let wifi = FakeChannel(.wifi)
        let id = try #require(registry.adopt(wifi, events: wifi.events, opening: .deckSendsHello))
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello())))), from: id)
        await #expect(throws: WifiService.SetupError.notConnectedByCable) {
            try await service.setUp(deviceId: "dp-a1b2c3d4e5f6", ssid: "Home", password: "x")
        }
        #expect(try store.deviceIds().isEmpty)
        #expect(!service.isListening)
    }

    @Test func failedSecondSetUpKeepsTheOldKey() async throws {
        let old = Data(repeating: 7, count: 32)
        try store.setKey(old, for: "dp-a1b2c3d4e5f6")
        let usb = FakeChannel(.usb)
        let id = try #require(registry.adopt(usb, events: usb.events, opening: .hostPings))
        // Another protocol version: WifiConfig may not be sent, so the set-up fails after the new key was made.
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello(version: 99))))), from: id)
        await #expect(throws: WifiService.SetupError.send(.firmwareMismatch)) {
            try await service.setUp(deviceId: "dp-a1b2c3d4e5f6", ssid: "n", password: "p")
        }
        #expect(try store.key(for: "dp-a1b2c3d4e5f6") == old)
        #expect(service.isListening)
        service.stop()
    }

    @Test func listensAgainAfterTheListenerFailed() async throws {
        try store.setKey(Data(repeating: 7, count: 32), for: "dp-a1b2c3d4e5f6")
        let service = WifiService(
            vault: LinkKeyVault(store: store), registry: registry,
            configuration: .init(ports: [0], loopbackOnly: true, advertise: false),
            retryDelay: .milliseconds(50), hostAddress: { "192.168.1.20" })
        await service.refresh()
        #expect(service.isListening)
        service.serverFailed()
        #expect(!service.isListening)
        #expect(await eventually { service.isListening })
        service.stop()
    }

    @Test func listensLaterWhenThePortWasTakenAtFirst() async throws {
        try store.setKey(Data(repeating: 7, count: 32), for: "dp-a1b2c3d4e5f6")
        let blocker = WifiServer(configuration: .init(ports: [0], loopbackOnly: true, advertise: false),
                                 hostId: "h", keyLookup: { _ in nil }, onLink: { _, _ in })
        let port = try await blocker.start()
        let service = WifiService(
            vault: LinkKeyVault(store: store), registry: registry,
            configuration: .init(ports: [port], loopbackOnly: true, advertise: false),
            retryDelay: .milliseconds(50), hostAddress: { nil })
        await service.refresh()
        #expect(!service.isListening)
        blocker.stop()
        #expect(await eventually { service.isListening })
        service.stop()
    }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct WebDeckTests {
    let store = InMemoryLinkKeyStore()
    let registry = DeviceRegistry(identity: testIdentity)
    let service: WifiService

    init() {
        let files = WebDeckFiles(files: ["/index.html": .init(contentType: "text/html; charset=utf-8", body: Data("<p>deck".utf8))])
        service = WifiService(
            vault: LinkKeyVault(store: store), registry: registry,
            configuration: .init(ports: [0], loopbackOnly: true, advertise: false, webDeck: files), hostAddress: { nil })
    }

    @Test func handsOutItsFilesAndNothingElse() async throws {
        let invitation = try await service.invite()
        defer { service.stop() }
        let (body, response) = try await URLSession.shared.data(from: URL(string: invitation.url(host: "127.0.0.1"))!)
        let http = try #require(response as? HTTPURLResponse)
        #expect(http.statusCode == 200)
        #expect(String(decoding: body, as: UTF8.self) == "<p>deck")
        #expect(http.value(forHTTPHeaderField: "X-Content-Type-Options") == "nosniff")
        #expect(http.value(forHTTPHeaderField: "Content-Security-Policy")?.contains("frame-ancestors 'none'") == true)
        for path in ["../../etc/passwd", "%2e%2e/index.html", "other"] {
            let (_, response) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:\(invitation.port)/\(path)")!)
            #expect((response as? HTTPURLResponse)?.statusCode == 404)
        }
    }

    @Test func anInvitedDeckIsKeptOnceItConnected() async throws {
        let invitation = try await service.invite()
        defer { service.stop() }
        let fragment = try #require(invitation.url(host: "mac.local").split(separator: "#").last)
        let parsed = try #require(WebDeckInvitation.parse(fragment: String(fragment)))
        #expect(parsed.deviceId == invitation.deviceId)
        #expect(try store.deviceIds().isEmpty)

        let deck = WifiTestDeck(port: invitation.port, deviceId: parsed.deviceId, linkKey: parsed.key)
        #expect(await deck.connect() != nil)
        #expect(await eventually { (try? store.key(for: invitation.deviceId)) == parsed.key })
        // Closing the window changes nothing any more.
        await service.withdraw(invitation.deviceId)
        #expect(service.isListening)
        #expect(try await service.invitation(for: invitation.deviceId) == invitation)
    }

    @Test func anUnusedInvitationEndsWithItsWindow() async throws {
        let invitation = try await service.invite()
        await service.withdraw(invitation.deviceId)
        #expect(!service.isListening)
        #expect(try store.deviceIds().isEmpty)
    }
}
