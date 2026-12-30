import DeckPultProtocol
import Foundation
import Testing

@testable import DeckPultLink

// Bluetooth without Bluetooth: a fake central and fake peers stand in for CoreBluetooth. No CBCentralManager is ever
// created here (CI machines have no Bluetooth, and the test process has no usage description).

/// Reproducible random numbers (SplitMix64), so a failing piece pattern can be replayed.
struct SeededRandom: RandomNumberGenerator {
    private var state: UInt64
    init(seed: UInt64) { state = seed }
    mutating func next() -> UInt64 {
        state &+= 0x9E37_79B9_7F4A_7C15
        var z = state
        z = (z ^ (z >> 30)) &* 0xBF58_476D_1CE4_E5B9
        z = (z ^ (z >> 27)) &* 0x94D0_49BB_1331_11EB
        return z ^ (z >> 31)
    }
}

/// Cuts bytes into pieces of random sizes between 1 and `maximum`.
func randomPieces(_ bytes: Data, maximum: Int, using random: inout SeededRandom) -> [Data] {
    var pieces: [Data] = []
    var start = bytes.startIndex
    while start < bytes.endIndex {
        let end = min(bytes.endIndex, start + Int.random(in: 1...maximum, using: &random))
        pieces.append(bytes.subdata(in: start..<end))
        start = end
    }
    return pieces
}

/// A deck's GATT connection as seen by the app, played by the test.
@MainActor
final class FakePeer: BluetoothPeer {
    let identifier = UUID()
    var onEvent: (@MainActor (BluetoothPeerEvent) -> Void)?

    /// Writes the system takes before the app must wait for `readyToSend`.
    var credits = Int.max
    var maximumWriteLength = 20
    var hasService = true
    var subscribeAllowed = true
    var canSendWriteWithoutResponse: Bool { credits > 0 }

    private(set) var subscribed = false
    private(set) var subscribeCalls: [Bool] = []
    private(set) var discoverCalls = 0
    private(set) var writes: [Data] = []
    /// Writes made while the system said it could take no more (must stay 0).
    private(set) var writesWithoutRoom = 0
    private var decoder = SerialFrameDecoder()
    private var inbox: [DPEnvelope] = []

    func discoverDataService() {
        discoverCalls += 1
        onEvent?(hasService ? .serviceReady : .serviceMissing)
    }

    func setSubscribed(_ subscribed: Bool) {
        subscribeCalls.append(subscribed)
        if subscribed, !subscribeAllowed { return onEvent?(.subscribeFailed) ?? () }
        self.subscribed = subscribed
        onEvent?(.subscription(subscribed))
    }

    func write(_ piece: Data) {
        if credits <= 0 { writesWithoutRoom += 1 }
        if credits != .max { credits -= 1 }
        writes.append(piece)
        for case .envelope(let bytes) in decoder.feed(piece) {
            inbox.append(try! DPEnvelope(serializedBytes: bytes))
        }
    }

    // Deck side.

    /// The system has room for `count` more writes.
    func grant(_ count: Int) {
        credits = credits == .max ? count : credits + count
        onEvent?(.readyToSend)
    }

    func notify(_ bytes: Data) { onEvent?(.received(bytes)) }

    /// Sends one envelope as a frame, cut into random notifications.
    func send(_ envelope: DPEnvelope, random: inout SeededRandom, maximum: Int = 20) {
        for piece in randomPieces(SerialFrame.encode(encoded(envelope)), maximum: maximum, using: &random) {
            notify(piece)
        }
    }

    /// Everything the host sent so far, decoded; empties the inbox.
    func take() -> [DPEnvelope] {
        defer { inbox.removeAll() }
        return inbox
    }

    func unsubscribedByDeck() {
        subscribed = false
        onEvent?(.subscription(false))
    }
}

/// The system's Bluetooth central, played by the test.
@MainActor
final class FakeCentral: BluetoothCentral {
    private(set) var availability: BluetoothAvailability
    var onEvent: (@MainActor (BluetoothCentralEvent) -> Void)?
    /// Decks the system is connected to.
    var connected: [FakePeer] = []
    /// Decks this Mac has seen before but is not connected to.
    var away: [FakePeer] = []
    /// Answer `connect` at once.
    var answersConnect = true
    private(set) var connectCalls: [UUID] = []
    private(set) var releaseCalls: [UUID] = []
    private(set) var pollCount = 0
    private(set) var callsWhileOff = 0

    init(_ availability: BluetoothAvailability = .poweredOn) { self.availability = availability }

    func connectedPeers() -> [any BluetoothPeer] {
        pollCount += 1
        if availability != .poweredOn { callsWhileOff += 1 }
        return connected
    }

    func knownPeers(_ identifiers: [UUID]) -> [any BluetoothPeer] {
        (connected + away).filter { identifiers.contains($0.identifier) }
    }

    func connect(_ peer: any BluetoothPeer) {
        if availability != .poweredOn { callsWhileOff += 1 }
        connectCalls.append(peer.identifier)
        if answersConnect { onEvent?(.connected(peer.identifier)) }
    }

    func release(_ peer: any BluetoothPeer) {
        if availability != .poweredOn { callsWhileOff += 1 }
        releaseCalls.append(peer.identifier)
        // CoreBluetooth confirms a cancelled local connection with a disconnect callback.
        onEvent?(.disconnected(peer.identifier))
    }

    func set(_ availability: BluetoothAvailability) {
        self.availability = availability
        onEvent?(.availabilityChanged(availability))
    }

    /// The deck's connection ends (out of range, switched off).
    func drop(_ peer: FakePeer) {
        connected.removeAll { $0 === peer }
        onEvent?(.disconnected(peer.identifier))
    }

    func connects(_ peer: FakePeer) { connected.append(peer) }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct BluetoothTests {
    let clock = ManualLinkClock()
    let registry: DeviceRegistry
    let central: FakeCentral
    let manager: BluetoothManager

    init() {
        registry = DeviceRegistry(identity: testIdentity, clock: clock, autoTick: false)
        let central = FakeCentral()
        self.central = central
        manager = BluetoothManager(registry: registry, autoPoll: false, makeCentral: { central })
    }

    private static func isOpeningPing(_ envelope: DPEnvelope) -> Bool {
        if case .ping = envelope.body { envelope.seq == 1 } else { false }
    }

    /// Lets a connected deck be found and linked. Returns the deck's next seq.
    @discardableResult
    private func link(_ peer: FakePeer, device: String = "dp-a1b2c3d4e5f6", seed: UInt64 = 1) async -> Bool {
        if !central.connected.contains(where: { $0 === peer }) { central.connects(peer) }
        manager.poll()
        guard peer.take().contains(where: Self.isOpeningPing) else { return false }
        var random = SeededRandom(seed: seed)
        peer.send(envelope(seq: 1, ack: 1, .hello(hello(device, transport: .ble))), random: &random)
        return await eventually { manager.state(ofPeer: peer.identifier) == .linked }
    }

    // MARK: - Remembered decks

    private func remembering(_ peer: FakePeer, saved: @escaping @MainActor ([UUID]) -> Void = { _ in }) -> BluetoothManager {
        let central = central
        central.away = [peer]
        central.answersConnect = false
        let manager = BluetoothManager(registry: registry, known: [peer.identifier], knownChanged: saved,
                                       autoPoll: false, makeCentral: { central })
        manager.start()
        return manager
    }

    @Test func aRememberedDeckIsAskedForAndWaitedFor() {
        let peer = FakePeer()
        let manager = remembering(peer)
        #expect(central.connectCalls == [peer.identifier])

        clock.advance(by: .seconds(3600))
        manager.poll()
        #expect(manager.state(ofPeer: peer.identifier) == .connecting, "a pending connect has no time limit")
        #expect(central.connectCalls.count == 1)
        #expect(central.releaseCalls.isEmpty)

        central.onEvent?(.connected(peer.identifier))
        #expect(peer.subscribed)
        #expect(manager.state(ofPeer: peer.identifier) == .opening)
    }

    @Test func aRememberedDeckThatRefusesToPairIsForgotten() {
        let peer = FakePeer()
        peer.subscribeAllowed = false
        var saved: [[UUID]] = []
        let manager = remembering(peer) { saved.append($0) }
        central.onEvent?(.connected(peer.identifier))
        #expect(saved == [[]])

        clock.advance(by: .seconds(60))
        manager.poll()
        manager.poll()
        #expect(central.connectCalls.count == 1, "not asked for again, so no pairing dialog comes back")
    }

    @Test func aRememberedDeckThatCannotBeReachedIsAskedForAgain() {
        let peer = FakePeer()
        let manager = remembering(peer)
        central.onEvent?(.failedToConnect(peer.identifier))
        manager.poll()
        #expect(central.connectCalls.count == 1)
        clock.advance(by: .seconds(30))
        manager.poll()
        #expect(central.connectCalls.count == 2)
    }

    @Test func aDeckThatAnsweredIsRemembered() async {
        let central = central
        var saved: [[UUID]] = []
        let manager = BluetoothManager(registry: registry, knownChanged: { saved.append($0) },
                                       autoPoll: false, makeCentral: { central })
        manager.start()
        let peer = FakePeer()
        central.connects(peer)
        manager.poll()
        var random = SeededRandom(seed: 3)
        peer.send(envelope(seq: 1, ack: 1, .hello(hello(transport: .ble))), random: &random)
        #expect(await eventually { saved == [[peer.identifier]] })
    }

    // MARK: - Opening and bytes

    @Test(arguments: [(UInt64(1), 20), (2, 182), (3, 244), (4, 512)])
    func opensASessionWithRandomPieces(seed: UInt64, mtuPayload: Int) async throws {
        manager.start()
        let peer = FakePeer()
        peer.maximumWriteLength = mtuPayload
        central.connects(peer)
        manager.poll()

        // Found without scanning, connected for local use, data service discovered, TX subscribed, then Ping seq 1.
        #expect(central.connectCalls == [peer.identifier])
        #expect(peer.discoverCalls == 1)
        #expect(peer.subscribed)
        #expect(manager.state(ofPeer: peer.identifier) == .opening)
        #expect(peer.take().filter(Self.isOpeningPing).count == 1)

        // The opening ping repeats once per second until Hello.
        clock.advance(by: .seconds(1))
        registry.tick()
        #expect(peer.take().filter(Self.isOpeningPing).count == 1)

        var random = SeededRandom(seed: seed)
        peer.send(envelope(seq: 1, ack: 1, .hello(hello(transport: .ble))), random: &random, maximum: mtuPayload)
        #expect(await eventually { registry.devices.first?.links == [.bluetooth] })
        #expect(manager.state(ofPeer: peer.identifier) == .linked)
        let ack = try #require(peer.take().first { if case .helloAck = $0.body { true } else { false } })
        #expect(ack.seq == 2, "the opening pings used seq 1, as on USB")

        // A large message goes out whole, in pieces no longer than the write limit.
        let data = Data((0..<30_000).map { _ in UInt8.random(in: 0...255, using: &random) })
        try registry.send(.iconChunk(.with { $0.iconID = "big"; $0.data = data }), to: "dp-a1b2c3d4e5f6")
        #expect(peer.take().map(\.iconChunk.data) == [data])
        #expect(peer.writes.allSatisfy { $0.count <= mtuPayload && !$0.isEmpty })

        // Deck -> app, cut differently.
        let messages = registry.messages()
        peer.send(envelope(seq: 2, .keyEvent(.with { $0.pageID = "main"; $0.keyID = "k1"; $0.press = .down })),
                  random: &random, maximum: mtuPayload)
        var iterator = messages.makeAsyncIterator()
        let received = await iterator.next()
        #expect(received?.envelope.keyEvent.keyID == "k1")
        #expect(received?.link == .bluetooth)
    }

    @Test func lostPieceCostsTheFrameOnly() async {
        let peer = FakePeer()
        let (channel, events) = BluetoothChannel.make(peer: peer, name: "test")
        var random = SeededRandom(seed: 7)
        let first = encoded(envelope(seq: 1, .hello(hello())))
        let second = encoded(envelope(seq: 2, .pong(.with { $0.timestampMs = 42 })))

        var pieces = randomPieces(SerialFrame.encode(first), maximum: 8, using: &random)
        pieces.remove(at: pieces.count / 2)  // lost
        for piece in pieces { channel.received(piece) }
        for piece in randomPieces(SerialFrame.encode(second), maximum: 8, using: &random) { channel.received(piece) }
        channel.received(Data("not a frame".utf8) + Data([0]))  // ignored, never shown as log
        channel.close(.local)

        var received: [ChannelEvent] = []
        for await event in events { received.append(event) }
        #expect(received.count == 2)
        if case .envelope(let bytes) = received.first { #expect(bytes == second) } else { Issue.record("no envelope") }
        if case .closed(.local) = received.last {} else { Issue.record("not closed") }
        #expect(peer.subscribeCalls == [false], "closing unsubscribes")
    }

    @Test func waitsForRoomInsteadOfDropping() {
        let peer = FakePeer()
        peer.credits = 3
        let (channel, _) = BluetoothChannel.make(peer: peer, name: "test")
        peer.onEvent = { if $0 == .readyToSend { channel.readyToSend() } }  // the manager's job
        let big = DPEnvelope.with { $0.seq = 5; $0.iconChunk = .with { $0.data = Data(repeating: 0xAB, count: 300) } }
        channel.send(encoded(big))
        #expect(peer.writes.count == 3)
        #expect(channel.pendingOutput > 0)

        peer.grant(2)
        #expect(peer.writes.count == 5)
        peer.grant(1000)
        #expect(channel.pendingOutput == 0)
        #expect(peer.writesWithoutRoom == 0)
        #expect(peer.take() == [big])

        // Order is kept across waits.
        peer.credits = 0
        let a = DPEnvelope.with { $0.seq = 6; $0.ping = DPPing() }
        let b = DPEnvelope.with { $0.seq = 7; $0.ping = DPPing() }
        channel.send(encoded(a))
        channel.send(encoded(b))
        #expect(peer.take().isEmpty)
        peer.grant(1000)
        #expect(peer.take() == [a, b])
    }

    @Test func deckThatStopsReadingIsDropped() async {
        let peer = FakePeer()
        peer.credits = 0
        let (channel, events) = BluetoothChannel.make(peer: peer, name: "test")
        let chunk = encoded(DPEnvelope.with { $0.iconChunk = .with { $0.data = Data(repeating: 1, count: 30_000) } })
        for _ in 0..<10 { channel.send(chunk) }
        #expect(channel.isClosed)
        #expect(peer.writes.isEmpty)
        #expect(peer.subscribeCalls == [false])
        var iterator = events.makeAsyncIterator()
        if case .closed(.transportClosed) = await iterator.next() {} else { Issue.record("not closed") }
    }

    @Test func disconnectMidFrameEndsTheLinkCleanly() async throws {
        manager.start()
        let peer = FakePeer()
        #expect(await link(peer))
        let messages = registry.messages()

        // Half a frame, then the deck is gone.
        let frame = SerialFrame.encode(encoded(envelope(seq: 2, .keyEvent(.with { $0.keyID = "lost" }))))
        peer.notify(frame.prefix(frame.count / 2))
        central.drop(peer)
        #expect(await eventually { registry.devices.isEmpty })
        #expect(manager.state(ofPeer: peer.identifier) == .idle)

        // It reconnects: a fresh session at once; the half frame is gone.
        central.connects(peer)
        manager.poll()
        #expect(peer.take().contains(where: Self.isOpeningPing))
        var random = SeededRandom(seed: 3)
        peer.send(envelope(seq: 1, ack: 1, .hello(hello(transport: .ble))), random: &random)
        peer.send(envelope(seq: 2, .keyEvent(.with { $0.keyID = "k2" })), random: &random)
        var iterator = messages.makeAsyncIterator()
        #expect(await iterator.next()?.envelope.keyEvent.keyID == "k2")
        #expect(registry.devices.first?.links == [.bluetooth])
    }

    @Test func unsubscribeEndsTheLink() async {
        manager.start()
        let peer = FakePeer()
        #expect(await link(peer))
        peer.unsubscribedByDeck()
        #expect(await eventually { registry.devices.isEmpty })
        #expect(central.releaseCalls == [peer.identifier])

        // Still connected: retried after the retry interval.
        clock.advance(by: .seconds(5))
        manager.poll()
        #expect(central.connectCalls.count == 2)
    }

    // MARK: - No Hello, retries

    @Test func noHelloLetsGoAndRetriesAfter30Seconds() {
        manager.start()
        let peer = FakePeer()
        central.connects(peer)
        manager.poll()
        #expect(peer.take().filter(Self.isOpeningPing).count == 1)
        for _ in 1...4 {
            clock.advance(by: .seconds(1))
            registry.tick()
        }
        #expect(peer.take().filter(Self.isOpeningPing).count == 4)

        clock.advance(by: .seconds(1))  // 5 s
        registry.tick()
        #expect(registry.linkCount == 0)
        #expect(peer.subscribeCalls == [true, false], "unsubscribed")
        #expect(central.releaseCalls == [peer.identifier], "let go of the app's use of the connection")
        #expect(manager.state(ofPeer: peer.identifier) == .idle)

        // Still connected (as a keyboard): tried again 30 s after the attempt.
        clock.advance(by: .seconds(24))
        manager.poll()  // 29 s
        #expect(central.connectCalls.count == 1)
        clock.advance(by: .seconds(1))
        manager.poll()
        #expect(central.connectCalls.count == 2)
    }

    @Test func reconnectIsTriedAtOnce() {
        manager.start()
        let peer = FakePeer()
        central.connects(peer)
        manager.poll()
        clock.advance(by: .seconds(5))
        registry.tick()
        #expect(registry.linkCount == 0)

        clock.advance(by: .seconds(3))
        central.connected = []
        manager.poll()
        clock.advance(by: .seconds(3))
        central.connects(peer)
        manager.poll()  // 11 s after the attempt
        #expect(central.connectCalls.count == 2)
    }

    @Test func deckWithoutUsableServiceIsRetriedAfter30Seconds() {
        manager.start()
        let noService = FakePeer()
        noService.hasService = false
        let notPairedHere = FakePeer()
        notPairedHere.subscribeAllowed = false
        central.connects(noService)
        central.connects(notPairedHere)
        manager.poll()
        #expect(registry.linkCount == 0)
        #expect(Set(central.releaseCalls) == [noService.identifier, notPairedHere.identifier])
        clock.advance(by: .seconds(29))
        manager.poll()
        #expect(central.connectCalls.count == 2)
        clock.advance(by: .seconds(1))
        manager.poll()
        #expect(central.connectCalls.count == 4)
    }

    @Test func slowSetUpIsAbandonedAndRetried() {
        manager.start()
        central.answersConnect = false
        let peer = FakePeer()
        central.connects(peer)
        manager.poll()
        #expect(manager.state(ofPeer: peer.identifier) == .connecting)
        clock.advance(by: .seconds(10))
        manager.poll()
        #expect(manager.state(ofPeer: peer.identifier) == .idle)
        #expect(central.releaseCalls == [peer.identifier], "the pending connect is cancelled")
        clock.advance(by: .seconds(4))
        manager.poll()
        #expect(central.connectCalls.count == 1, "the user may still be typing the pairing code")
        clock.advance(by: .seconds(1))
        manager.poll()
        #expect(central.connectCalls.count == 2, "retried 30 s after the attempt, no reconnect needed")
    }

    @Test func deckThatFellSilentIsRetried() async {
        manager.start()
        let peer = FakePeer()
        #expect(await link(peer))
        clock.advance(by: .seconds(15))
        registry.tick()
        #expect(registry.devices.isEmpty)
        #expect(manager.state(ofPeer: peer.identifier) == .idle)
        clock.advance(by: .seconds(5))
        manager.poll()
        #expect(central.connectCalls.count == 2)
    }

    @Test func wakeStartsAFreshSession() async {
        manager.start()
        let peer = FakePeer()
        #expect(await link(peer))
        _ = peer.take()
        manager.systemDidWake()
        #expect(registry.devices.isEmpty)
        clock.advance(by: .seconds(1))
        manager.poll()
        #expect(peer.take().contains(where: Self.isOpeningPing))
    }

    // MARK: - Bluetooth states

    @Test func bluetoothOffAndOnAgainLeavesUSBAlone() async {
        manager.start()
        let usb = FakeChannel(.usb)
        let usbID = registry.adopt(usb, events: usb.events, opening: .hostPings)!
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello("dp-000000000001"))))), from: usbID)
        let peer = FakePeer()
        #expect(await link(peer, device: "dp-000000000002"))
        #expect(registry.devices.count == 2)

        central.set(.poweredOff)
        #expect(manager.availability == .poweredOff)
        #expect(await eventually { registry.devices.map(\.id) == ["dp-000000000001"] })
        #expect(usb.closedReason == nil)
        manager.poll()
        #expect(central.callsWhileOff == 0, "nothing is asked of a central that is off")

        central.set(.resetting)
        central.set(.unauthorized)
        #expect(central.callsWhileOff == 0)
        #expect(registry.devices.map(\.id) == ["dp-000000000001"])

        _ = peer.take()
        central.set(.poweredOn)
        #expect(peer.take().contains(where: Self.isOpeningPing), "found again as soon as Bluetooth is on")
        var random = SeededRandom(seed: 9)
        peer.send(envelope(seq: 1, ack: 1, .hello(hello("dp-000000000002", transport: .ble))), random: &random)
        #expect(await eventually { registry.devices.count == 2 })
        #expect(usb.closedReason == nil)
    }

    @Test func unauthorizedOrUnsupportedNeverTouchesTheCentral() {
        for state in [BluetoothAvailability.unauthorized, .unsupported, .unknown] {
            let central = FakeCentral(state)
            central.connects(FakePeer())
            let manager = BluetoothManager(registry: registry, autoPoll: false, makeCentral: { central })
            manager.start()
            manager.poll()
            #expect(manager.availability == state)
            #expect(central.pollCount == 0)
            #expect(central.connectCalls.isEmpty)
        }
    }

    @Test func withoutUsageDescriptionBluetoothStaysOff() {
        let manager = BluetoothManager(registry: registry, autoPoll: false, makeCentral: { nil })
        manager.start()
        manager.poll()
        #expect(manager.availability == .notConfigured)
        // The test runner has no usage description, so the real central would refuse to be created here.
        // (Not tried: if a runner ever had one, a CBCentralManager would be created.)
        #expect(!CoreBluetoothCentral.isConfigured)
    }

    // MARK: - Registry

    @Test func failsOverFromUSBToBluetoothToWifi() async throws {
        manager.start()
        let device = "dp-a1b2c3d4e5f6"
        let usb = FakeChannel(.usb)
        let usbID = registry.adopt(usb, events: usb.events, opening: .hostPings)!
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello(device))))), from: usbID)
        let wifi = FakeChannel(.wifi)
        let wifiID = registry.adopt(wifi, events: wifi.events, opening: .deckSendsHello)!
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello(device, transport: .wifi))))), from: wifiID)
        let peer = FakePeer()
        #expect(await link(peer, device: device))
        #expect(registry.devices.map(\.links) == [[.usb, .bluetooth, .wifi]])
        _ = peer.take()

        #expect(try registry.send(.activePage(.with { $0.pageID = "1" }), to: device) == .usb)
        registry.close(usbID, reason: .transportClosed)
        #expect(try registry.send(.activePage(.with { $0.pageID = "2" }), to: device) == .bluetooth)
        // Wi-Fi set-up may go over Bluetooth.
        #expect(try registry.send(.wifiConfig(.with { $0.ssid = "Home" }), to: device,
                                  over: WifiService.setupLinks) == .bluetooth)
        #expect(peer.take().map(\.activePage.pageID) == ["2", ""])

        central.drop(peer)
        #expect(await eventually { registry.devices.first?.links == [.wifi] })
        #expect(try registry.send(.activePage(.with { $0.pageID = "3" }), to: device) == .wifi)
        #expect(throws: LinkError.notConnected) {
            try registry.send(.wifiConfig(DPWifiConfig()), to: device, over: WifiService.setupLinks)
        }
        #expect(usb.sent.map(\.activePage.pageID).filter { !$0.isEmpty } == ["1"])
        #expect(wifi.sent.map(\.activePage.pageID).filter { !$0.isEmpty } == ["3"])
    }

    @Test func twoDecksStayApart() async throws {
        manager.start()
        let first = FakePeer()
        let second = FakePeer()
        second.maximumWriteLength = 100
        #expect(await link(first, device: "dp-000000000001", seed: 11))
        #expect(await link(second, device: "dp-000000000002", seed: 12))
        #expect(registry.devices.map(\.id) == ["dp-000000000001", "dp-000000000002"])
        #expect(registry.devices.allSatisfy { $0.links == [.bluetooth] })
        _ = first.take()
        _ = second.take()

        try registry.send(.activePage(.with { $0.pageID = "a" }), to: "dp-000000000001")
        try registry.send(.activePage(.with { $0.pageID = "b" }), to: "dp-000000000002")
        #expect(first.take().map(\.activePage.pageID) == ["a"])
        #expect(second.take().map(\.activePage.pageID) == ["b"])

        central.drop(first)
        #expect(await eventually { registry.devices.map(\.id) == ["dp-000000000002"] })
        #expect(manager.state(ofPeer: second.identifier) == .linked)
    }

    @Test func stopLetsGoOfEverything() async {
        manager.start()
        let peer = FakePeer()
        #expect(await link(peer))
        manager.stop()
        #expect(registry.devices.isEmpty)
        #expect(central.releaseCalls == [peer.identifier])
        #expect(peer.subscribeCalls.last == false)
    }
}
