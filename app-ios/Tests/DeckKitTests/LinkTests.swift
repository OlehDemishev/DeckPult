import CryptoKit
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing
@testable import DeckKit
@testable import DeckUI

/// The Mac app's side of the link, on this computer only.
@MainActor final class TestComputer {
    nonisolated static let deviceId = "dp-0123456789ab"
    nonisolated static let key = Data(repeating: 7, count: 32)
    final class Inbox { var bodies: [DPEnvelope.OneOf_Body] = [] }

    let registry: DeviceRegistry
    let server: WifiServer
    let port: UInt16
    let inbox = Inbox()

    init(port: UInt16 = 0) async throws {
        let registry = DeviceRegistry(identity: HostIdentity(hostId: "host-1", hostName: "Mac mini", appVersion: "0"))
        let server = WifiServer(configuration: .init(ports: [port], loopbackOnly: true, advertise: false), hostId: "host-1",
                                keyLookup: { $0 == Self.deviceId ? Self.key : nil },
                                onLink: { connection, events in
                                    Task { @MainActor in registry.adopt(connection, events: events, opening: .deckSendsHello) }
                                })
        (self.registry, self.server) = (registry, server)
        self.port = try await server.start()
        let messages = registry.messages()
        Task { [inbox] in for await message in messages { if let body = message.envelope.body { inbox.bodies.append(body) } } }
    }

    func send(_ body: DPEnvelope.OneOf_Body) {
        #expect(throws: Never.self) { _ = try registry.send(body, to: Self.deviceId) }
    }

    func send(pages: [DPPage], start: String) {
        send(.layoutBegin(.with { ($0.layoutID, $0.revision, $0.pageCount, $0.startPageID) = ("l", 3, UInt32(pages.count), start) }))
        for (index, page) in pages.enumerated() {
            send(.layoutPage(.with { ($0.revision, $0.index, $0.page) = (3, UInt32(index), page) }))
        }
        send(.layoutCommit(.with { $0.revision = 3 }))
    }
}

/// The deck against the Mac app's real server and registry, over a real WebSocket on this computer.
@MainActor @Suite(.serialized) struct LinkTests {
    private func deck(port: UInt16, key: Data = TestComputer.key) -> (Deck, MemoryPairingStore) {
        let store = MemoryPairingStore(Pairing(deviceId: TestComputer.deviceId, key: key, host: "127.0.0.1", port: port))
        return (Deck(store: store), store)
    }

    private func wait(_ what: String, seconds: Double = 5, for condition: () -> Bool) async {
        let end = ContinuousClock.now + .seconds(seconds)
        while !condition(), ContinuousClock.now < end { try? await Task.sleep(for: .milliseconds(10)) }
        #expect(condition(), "\(what)")
    }

    private static let pages: [DPPage] = [
        .with {
            $0.pageID = "home"
            $0.name = "Home"
            $0.mode = .grid
            ($0.cols, $0.rows) = (5, 3)
            $0.tiles = [
                .with { ($0.keyID, $0.kind, $0.label, $0.iconID) = ("a", .hid, "Save", iconId) },
                .with { ($0.keyID, $0.kind, $0.targetPageID, $0.col) = ("lights", .folder, "lights", 1) },
                .with { ($0.keyID, $0.kind, $0.col) = ("dial", .encoder, 2) },
            ]
        },
        .with {
            $0.pageID = "lights"
            $0.name = "Lights"
            $0.mode = .grid
            $0.tiles = [.with { ($0.keyID, $0.kind) = ("back", .folder) }]
        },
        .with {
            $0.pageID = "keys"
            $0.name = "Keys"
            $0.swipes = [.with { ($0.direction, $0.action, $0.hidActions) = (.up, .hid, [DPHidAction()]) }]
        },
    ]
    /// 2 x 1 pixels: red, half transparent blue.
    private static let icon = Data("DPI1".utf8) + Data([2, 0, 1, 0, 2, 0, 0, 0, 0, 0, 255, 255, 255, 0, 0, 128, 0, 1])
    private static let iconId = "i-" + SHA256.hash(data: icon).prefix(10).map { String(format: "%02x", $0) }.joined()

    @Test func connectsTakesPagesAndPressesKeys() async throws {
        let computer = try await TestComputer()
        defer { computer.server.stop() }
        let (deck, store) = deck(port: computer.port)
        deck.resize(width: 744, height: 1133)
        deck.start()
        defer { deck.stop() }
        await wait("connected") { deck.status == .connected && computer.registry.devices.count == 1 }
        #expect(deck.hostName == "Mac mini")
        #expect(store.pairing?.hostId == "host-1")
        let hello = try #require(computer.registry.devices.first?.hello)
        #expect((hello.boardID, hello.width, hello.height, hello.capabilities.questions) == ("web-deck", 1133, 744, true))

        computer.send(pages: Self.pages, start: "home")
        await wait("pages") { deck.layout?.revision == 3 }
        #expect(deck.pageId == "home")
        await wait("asks for the icon") {
            computer.inbox.bodies.contains { if case .layoutState(let state) = $0 { state.revision == 3 && state.missingIcons == [Self.iconId] } else { false } }
        }
        computer.send(.iconChunk(.with { ($0.iconID, $0.totalSize, $0.data) = (Self.iconId, UInt32(Self.icon.count), Self.icon) }))
        await wait("icon") { deck.images[Self.iconId]?.width == 2 }

        computer.send(.tileUpdate(.with { ($0.pageID, $0.keyID, $0.valueText, $0.progress, $0.toggleState) = ("home", "a", "42%", 0.42, true) }))
        computer.send(.tileUpdate(.with { ($0.pageID, $0.keyID, $0.progress) = ("@side", "volume", 0.5) }))
        await wait("live values") { deck.side?.volume == 0.5 }
        let tile = try #require(deck.live("home", "a"))
        #expect(tile.value == "42%" && tile.isOn && abs((tile.progress ?? 0) - 0.42) < 0.001)

        computer.inbox.bodies = []
        deck.press("a")
        deck.press("a", long: true)
        deck.turn("dial", by: -2)
        deck.changeVolume(by: 7)
        deck.setLight(true)
        deck.press("lights")
        #expect(deck.pageId == "lights")
        deck.press("back")
        #expect(deck.pageId == "home")
        await wait("all input") { computer.inbox.bodies.count == 9 }
        let keys = computer.inbox.bodies.compactMap { if case .keyEvent(let key) = $0 { "\(key.pageID)/\(key.keyID) \(key.press)" } else { nil } }
        #expect(keys == ["home/a down", "home/a up", "home/a down", "home/a long", "home/a up", "@side/light down", "@side/light up"])
        let turns = computer.inbox.bodies.compactMap { if case .encoderEvent(let turn) = $0 { "\(turn.pageID)/\(turn.encoderID) \(turn.delta)" } else { nil } }
        #expect(turns == ["home/dial -2", "@side/volume 7"])
    }

    @Test func swipesGoRoundAndPressKeys() async throws {
        let computer = try await TestComputer()
        defer { computer.server.stop() }
        let (deck, _) = deck(port: computer.port)
        deck.start()
        defer { deck.stop() }
        await wait("connected") { deck.status == .connected && !computer.registry.devices.isEmpty }
        computer.send(pages: Self.pages, start: "home")
        await wait("pages") { deck.layout != nil }
        deck.swipe(.right)
        #expect(deck.pageId == "keys")
        #expect(deck.effect(of: .up) == .keys)
        deck.swipe(.up)
        await wait("swipe key") { computer.inbox.bodies.contains { if case .keyEvent(let key) = $0 { key.keyID == "swipe_up" } else { false } } }
        deck.swipe(.left)
        #expect(deck.pageId == "home")

        // The same with a finger: a quick flick goes on by itself, a slow short pull comes back.
        let hands = Hands(deck: deck, metrics: Metrics(size: CGSize(width: 1133, height: 744), safe: .init()))
        hands.calm = true
        func drag(by distance: Double, over time: Double) {
            hands.began(1, at: CGPoint(x: 700, y: 640), time: 0)
            for step in 1...10 { hands.moved(1, to: CGPoint(x: 700 + distance * Double(step) / 10, y: 640), time: time * Double(step) / 10) }
            hands.ended(1, at: CGPoint(x: 700 + distance, y: 640), time: time, cancelled: false)
        }
        drag(by: -150, over: 1.5)
        #expect(deck.pageId == "home")
        drag(by: -150, over: 0.1)
        #expect(deck.pageId == "lights")
        #expect(hands.offset == 0 && hands.zoom == nil)
        drag(by: 150, over: 0.1)
        #expect(deck.pageId == "home")

        // A tap opens the folder out of its tile; it can be turned back on its way.
        hands.calm = false
        let page = try #require(deck.page("home"))
        let arrangement = hands.arrangement(page)
        let folder = hands.frame(arrangement.cells[1], in: arrangement)
        hands.began(2, at: CGPoint(x: folder.midX, y: folder.midY), time: 0)
        #expect(hands.pressed == [.tile("lights")])
        hands.ended(2, at: CGPoint(x: folder.midX, y: folder.midY), time: 0.1, cancelled: false)
        #expect(deck.pageId == "lights")
        #expect(hands.zoom == .init(top: "lights", below: "home", tile: folder))
        try await Task.sleep(for: .milliseconds(80))
        deck.press("back")
        hands.pageChanged()
        #expect(hands.zoom?.top == "lights")
        await wait("closed again") { hands.zoom == nil && hands.open == 1 }
    }

    @Test func comesBackAfterTheComputerWasAway() async throws {
        let first = try await TestComputer()
        let (deck, _) = deck(port: first.port)
        deck.start()
        defer { deck.stop() }
        await wait("connected") { deck.status == .connected && !first.registry.devices.isEmpty }
        first.send(pages: Self.pages, start: "home")
        await wait("pages") { deck.layout != nil }
        first.registry.closeAll()
        first.server.stop()
        await wait("notices") { deck.status == .connecting }
        #expect(deck.layout != nil, "the pages stay on the screen")
        let second = try await TestComputer(port: first.port)
        defer { second.server.stop() }
        await wait("connected again", seconds: 12) { deck.status == .connected }
    }

    @Test func doesNotTrustAComputerWithAnotherKey() async throws {
        let computer = try await TestComputer()
        defer { computer.server.stop() }
        let (deck, _) = deck(port: computer.port, key: Data(repeating: 8, count: 32))
        deck.start()
        defer { deck.stop() }
        try await Task.sleep(for: .seconds(1))
        #expect(deck.status == .connecting)
        #expect(computer.registry.devices.isEmpty)
    }

    @Test func showsAQuestionAndGuardsItsAnswer() async throws {
        let computer = try await TestComputer()
        defer { computer.server.stop() }
        let (deck, _) = deck(port: computer.port)
        deck.start()
        defer { deck.stop() }
        await wait("connected") { deck.status == .connected && !computer.registry.devices.isEmpty }
        computer.send(pages: Self.pages, start: "home")
        computer.send(.question(.with { ($0.id, $0.text, $0.answers, $0.pageIds) = ("q", "Go?", ["Yes", "No"], ["lights"]) }))
        await wait("question") { deck.question != nil }
        #expect(deck.openQuestion == nil, "not on this page")
        deck.press("lights")
        #expect(deck.openQuestion?.id == "q")
        deck.answer(.first)
        #expect(!deck.questionWaiting, "too soon")
        try await Task.sleep(for: .seconds(1.1))
        deck.answer(.first)
        await wait("answer") { computer.inbox.bodies.contains { if case .questionAnswer(let answer) = $0 { answer.id == "q" && answer.action == .first } else { false } } }
        deck.answer(.close)
        #expect(deck.openQuestion == nil)
    }
}
