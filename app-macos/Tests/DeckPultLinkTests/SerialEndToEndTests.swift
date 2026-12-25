import DeckPultProtocol
import Darwin
import Foundation
import Testing

@testable import DeckPultLink

/// A deck played by the test on the master side of a pseudo terminal; the app opens the slave side like a USB port.
@MainActor
final class PtyDeck {
    let master: Int32
    let slave: Int32
    let path: String
    private var decoder = SerialFrameDecoder()
    private var inbox: [DPEnvelope] = []

    init() throws {
        var master: Int32 = -1
        var slave: Int32 = -1
        guard openpty(&master, &slave, nil, nil, nil) == 0 else { throw POSIXError(.ENOTTY) }
        self.master = master
        self.slave = slave
        var name = [CChar](repeating: 0, count: 128)
        guard ttyname_r(slave, &name, name.count) == 0 else { throw POSIXError(.ENOTTY) }
        path = String(decoding: name.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
        _ = fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK)
    }

    deinit {
        close(master)
        close(slave)
    }

    func write(_ data: Data) {
        data.withUnsafeBytes { _ = Darwin.write(master, $0.baseAddress, $0.count) }
    }

    func send(_ envelope: DPEnvelope) {
        write(SerialFrame.encode(encoded(envelope)))
    }

    /// Reads what the host wrote so far.
    func poll() {
        var buffer = [UInt8](repeating: 0, count: 4096)
        while true {
            let count = read(master, &buffer, buffer.count)
            guard count > 0 else { return }
            for case .envelope(let data) in decoder.feed(buffer[..<count]) {
                inbox.append(try! DPEnvelope(serializedBytes: data))
            }
        }
    }

    /// Waits for the first envelope that matches, removing it and everything before it.
    func next(timeout: Duration = .seconds(30), where match: (DPEnvelope) -> Bool) async -> DPEnvelope? {
        let deadline = ContinuousClock.now + timeout
        while ContinuousClock.now < deadline {
            poll()
            if let index = inbox.firstIndex(where: match) {
                let found = inbox[index]
                inbox.removeFirst(index + 1)
                return found
            }
            try? await Task.sleep(for: .milliseconds(10))
        }
        return nil
    }

    func drain() -> [DPEnvelope] {
        poll()
        defer { inbox.removeAll() }
        return inbox
    }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct SerialEndToEndTests {
    static let timings = SessionTimings(
        openingPingInterval: .milliseconds(100), helloTimeout: .milliseconds(800),
        pingInterval: .milliseconds(200), idleTimeout: .seconds(2))

    let registry = DeviceRegistry(identity: testIdentity, timings: timings)
    let manager: USBManager

    init() {
        manager = USBManager(registry: registry, policy: .init(retry: .milliseconds(200), reopenDelay: .milliseconds(100)))
    }

    @Test func sessionOverPseudoTerminal() async throws {
        let deck = try PtyDeck()
        let messages = registry.messages()
        manager.portAppeared(id: 1, path: deck.path)

        // The host opens the session: Ping with seq 1.
        let ping = try #require(await deck.next { if case .ping = $0.body { $0.seq == 1 } else { false } })
        #expect(ping.seq == 1)

        // The port is configured as docs/LINK.md and SerialChannel describe: raw, HUPCL off.
        var options = termios()
        #expect(tcgetattr(deck.slave, &options) == 0)
        #expect(options.c_cflag & tcflag_t(HUPCL) == 0)
        #expect(options.c_lflag & tcflag_t(ICANON | ECHO) == 0)

        // Boot log and garbage before the Hello must not disturb anything.
        deck.write(Data("ESP-ROM:esp32s3-20210327\r\nboot: ok\n".utf8))
        deck.write(Data([0x05, 0x01, 0x00, 0xFF, 0xFE, 0x00]))
        deck.send(envelope(seq: 1, ack: 1, .hello(hello())))

        let ack = try #require(await deck.next { if case .helloAck = $0.body { true } else { false } })
        #expect(ack.helloAck.hostID == testIdentity.hostId)
        #expect(await eventually { registry.devices.first?.links == [.usb] })
        #expect(manager.state(ofPort: 1) == .linked)

        // The host keeps the link alive with pings; the deck answers.
        let keepAlive = try #require(await deck.next { if case .ping = $0.body { $0.seq > 1 } else { false } })
        deck.send(envelope(seq: 2, ack: keepAlive.seq, .pong(.with { $0.timestampMs = keepAlive.ping.timestampMs })))

        // App -> deck.
        try registry.send(.activePage(.with { $0.pageID = "main" }), to: "dp-a1b2c3d4e5f6")
        let page = try #require(await deck.next { if case .activePage = $0.body { true } else { false } })
        #expect(page.activePage.pageID == "main")

        // Deck -> app, with log text in between.
        deck.write(Data("I (5) deck: key\n".utf8))
        deck.send(envelope(seq: 3, .keyEvent(.with { $0.pageID = "main"; $0.keyID = "k1"; $0.press = .down })))
        var iterator = messages.makeAsyncIterator()
        let received = await iterator.next()
        #expect(received?.envelope.keyEvent.keyID == "k1")
        #expect(received?.link == .usb)

        // Unplugged.
        manager.portDisappeared(id: 1)
        #expect(await eventually { registry.devices.isEmpty })
        #expect(manager.state(ofPort: 1) == nil)
    }

    @Test func silentPortIsLeftAlone() async throws {
        let deck = try PtyDeck()
        manager.portAppeared(id: 2, path: deck.path)
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
        #expect(await eventually { manager.state(ofPort: 2) == .leftAlone })
        _ = deck.drain()
        try await Task.sleep(for: .milliseconds(600))
        #expect(deck.drain().isEmpty, "the host must not touch the port again")
        #expect(registry.linkCount == 0)

        // Plugged in again (a new registry entry): it is tried again.
        manager.portDisappeared(id: 2)
        manager.portAppeared(id: 3, path: deck.path)
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
    }

    @Test func busyPortIsRetried() async throws {
        let deck = try PtyDeck()
        let holder = open(deck.path, O_RDWR | O_NOCTTY | O_NONBLOCK)
        #expect(holder >= 0)
        #expect(flock(holder, LOCK_EX | LOCK_NB) == 0)

        manager.portAppeared(id: 4, path: deck.path)
        #expect(await eventually { manager.state(ofPort: 4) == .busy })
        try await Task.sleep(for: .milliseconds(300))
        #expect(deck.drain().isEmpty)

        close(holder)
        let ping = await deck.next { if case .ping = $0.body { true } else { false } }
        #expect(ping != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { registry.devices.count == 1 })
        manager.stop()
        #expect(await eventually { registry.devices.isEmpty })
    }

    @Test func heldPortsAreFreeForAnotherProgram() async throws {
        let deck = try PtyDeck()
        manager.portAppeared(id: 7, path: deck.path)
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
        manager.hold()
        #expect(manager.state(ofPort: 7) == .leftAlone)
        // The port can be locked by the flashing tool now, and nobody writes to it.
        let tool = open(deck.path, O_RDWR | O_NOCTTY | O_NONBLOCK)
        #expect(tool >= 0)
        #expect(await eventually { flock(tool, LOCK_EX | LOCK_NB) == 0 })
        // The board restarts: its port comes back and is still left alone.
        manager.portDisappeared(id: 7)
        manager.portAppeared(id: 8, path: deck.path)
        _ = deck.drain()
        try await Task.sleep(for: .milliseconds(600))
        #expect(deck.drain().isEmpty)
        #expect(!manager.hasDeck(onPath: deck.path))

        close(tool)
        manager.release()
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { manager.hasDeck(onPath: deck.path) })
        // A deck that works is not disturbed.
        manager.hold()
        #expect(manager.state(ofPort: 8) == .linked)
        manager.release()
        manager.stop()
    }

    @Test func deckThatFellSilentIsRetriedUntilItAnswers() async throws {
        let deck = try PtyDeck()
        manager.portAppeared(id: 5, path: deck.path)
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { registry.devices.count == 1 })
        _ = deck.drain()

        // Silence: dropped after the idle timeout, then retried with fresh sessions, not left alone.
        #expect(await eventually(timeout: .seconds(4)) { registry.devices.isEmpty })
        #expect(await deck.next { if case .ping = $0.body { $0.seq == 1 } else { false } } != nil)
        try await Task.sleep(for: .seconds(1.2))  // longer than the Hello timeout plus the retry interval
        #expect(manager.state(ofPort: 5) != .leftAlone)
        _ = deck.drain()
        #expect(await deck.next { if case .ping = $0.body { $0.seq == 1 } else { false } } != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { registry.devices.count == 1 })
        manager.stop()
    }

    @Test func wakeStartsAFreshSession() async throws {
        let deck = try PtyDeck()
        manager.portAppeared(id: 6, path: deck.path)
        #expect(await deck.next { if case .ping = $0.body { true } else { false } } != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { registry.devices.count == 1 })
        _ = deck.drain()

        manager.systemDidWake()
        #expect(registry.devices.isEmpty)
        #expect(await deck.next { if case .ping = $0.body { $0.seq == 1 } else { false } } != nil)
        deck.send(envelope(seq: 1, .hello(hello())))
        #expect(await eventually { registry.devices.count == 1 })
        manager.stop()
    }
}
