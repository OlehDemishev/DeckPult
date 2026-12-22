import DeckPultProtocol
import Foundation
import Testing

@testable import DeckPultLink

@Suite struct SessionTests {
    typealias Action = SessionMachine.Action

    private func sent(_ actions: [Action]) -> [DPEnvelope] {
        actions.compactMap { if case .send(let envelope) = $0 { envelope } else { nil } }
    }

    private func usbSession(at now: Duration = .zero) -> SessionMachine {
        SessionMachine(opening: .hostPings, identity: testIdentity, now: now)
    }

    @Test func usbOpeningPingsWithSeqOneEverySecond() {
        var session = usbSession()
        let first = sent(session.start(now: .zero))
        #expect(first.count == 1)
        #expect(first[0].seq == 1)
        #expect(first[0].ping.timestampMs == 0)
        #expect(sent(session.tick(now: .milliseconds(999))).isEmpty)
        let second = sent(session.tick(now: .seconds(1)))
        #expect(second.map(\.seq) == [1])
        if case .ping = second.first?.body {} else { Issue.record("expected Ping") }
        #expect(session.nextDeadline == .seconds(2))
    }

    @Test func usbNoHelloWithinFiveSecondsCloses() {
        var session = usbSession()
        _ = session.start(now: .zero)
        for second in 1...4 { #expect(!session.tick(now: .seconds(second)).contains(.close(.noHello))) }
        #expect(session.tick(now: .seconds(5)) == [.close(.noHello)])
        #expect(session.isClosed)
        #expect(session.tick(now: .seconds(6)).isEmpty)
    }

    @Test func helloIsAnsweredWithHelloAck() throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        let deckHello = hello()
        let actions = session.receive(encoded(envelope(seq: 1, ack: 1, .hello(deckHello))), now: .milliseconds(300))
        #expect(actions.first == .established(deckHello))
        let ack = try #require(sent(actions).first)
        #expect(ack.seq == 2)  // seq 1 went to the opening pings
        #expect(ack.ack == 1)
        #expect(ack.helloAck.hostID == testIdentity.hostId)
        #expect(ack.helloAck.hostName == testIdentity.hostName)
        #expect(ack.helloAck.protocolVersion == DeckPultProtocol.version)
        #expect(session.isCompatible)
    }

    @Test func wifiHelloAckStartsAtSeqOne() throws {
        var session = SessionMachine(opening: .deckSendsHello, identity: testIdentity, now: .zero)
        #expect(session.start(now: .zero).isEmpty)
        let ack = try #require(sent(session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)).first)
        #expect(ack.seq == 1)
        #expect(ack.ack == 1)
    }

    @Test func pingsEveryFiveSecondsAndDropsAfterFifteenQuiet() {
        var session = usbSession()
        _ = session.start(now: .zero)
        _ = session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)
        #expect(sent(session.tick(now: .milliseconds(4_999))).isEmpty)
        let ping = sent(session.tick(now: .seconds(5)))
        #expect(ping.count == 1)
        #expect(ping[0].ping.timestampMs == 5_000)
        #expect(ping[0].seq == 3)
        // The deck answers at 6 s: the idle timer restarts from there.
        _ = session.receive(encoded(envelope(seq: 2, .pong(.with { $0.timestampMs = 5_000 }))), now: .seconds(6))
        #expect(!session.tick(now: .seconds(20)).contains(.close(.idle)))
        #expect(session.tick(now: .seconds(21)).contains(.close(.idle)))
    }

    @Test func answersPingWithSameTimestamp() throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        _ = session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)
        let pong = try #require(sent(session.receive(
            encoded(envelope(seq: 2, .ping(.with { $0.timestampMs = 777 }))), now: .seconds(1))).first)
        #expect(pong.pong.timestampMs == 777)
        #expect(pong.ack == 2)
    }

    @Test func onlyRuleTwoMessagesBeforeHelloAck() throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        let actions = session.receive(encoded(envelope(seq: 4, .keyEvent(.with { $0.keyID = "k1" }))), now: .zero)
        let error = try #require(sent(actions).first)
        #expect(error.error.code == .unexpectedMessage)
        #expect(error.error.inReplyTo == 4)
        #expect(!actions.contains { if case .deliver = $0 { true } else { false } })
        // An invalid message does not count as life: the Hello timer still runs out.
        #expect(session.tick(now: .seconds(5)) == [.close(.noHello)])
    }

    @Test func versionMismatchKeepsLinkForRuleTwoOnly() throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        let actions = session.receive(encoded(envelope(seq: 1, .hello(hello(version: 99)))), now: .zero)
        #expect(actions.contains(.established(hello(version: 99))))
        #expect(!session.isCompatible)
        let key = session.receive(encoded(envelope(seq: 2, .keyEvent(.with { $0.keyID = "k1" }))), now: .seconds(1))
        #expect(sent(key).first?.error.code == .unexpectedMessage)
        #expect(throws: LinkError.firmwareMismatch) { try session.outgoing(.activePage(.with { $0.pageID = "p" })) }
        // The update that ends the mismatch passes, both ways.
        _ = try session.outgoing(.firmwareFinish(.init()))
        #expect(SessionMachine.allowedOnMismatch(.firmwareStatus(.init())) && !SessionMachine.allowedBeforeHelloAck(.firmwareStatus(.init())))
        #expect(throws: Never.self) { try session.outgoing(.ping(DPPing())) }
        // Pings keep the link alive.
        #expect(sent(session.receive(encoded(envelope(seq: 3, .ping(DPPing()))), now: .seconds(14))).count == 1)
        #expect(!session.tick(now: .seconds(15)).contains(.close(.idle)))
    }

    @Test func deliversAppMessagesInOrderWithAck() throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        _ = session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)
        let key = envelope(seq: 2, .keyEvent(.with { $0.keyID = "k1"; $0.press = .down }))
        #expect(session.receive(encoded(key), now: .zero) == [.deliver(key)])
        let out = try session.outgoing(.activePage(.with { $0.pageID = "main" }))
        #expect(out.seq == 3)
        #expect(out.ack == 2)
    }

    @Test func lateDuplicateHelloIsIgnoredButOtherDeviceCloses() {
        var session = usbSession()
        _ = session.start(now: .zero)
        _ = session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)
        #expect(session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero).isEmpty)
        #expect(session.receive(encoded(envelope(seq: 1, .hello(hello("dp-000000000001")))), now: .zero)
            == [.close(.protocolViolation)])
    }

    @Test func undecodableBytesGetAnErrorAndDoNotCount() {
        var session = SessionMachine(opening: .deckSendsHello, identity: testIdentity, now: .zero)
        let actions = session.receive(Data([0xFF, 0xFF, 0xFF]), now: .seconds(1))
        #expect(sent(actions).first?.error.code == .unexpectedMessage)
        #expect(session.tick(now: .seconds(5)) == [.close(.noHello)])
    }

    @Test(arguments: ["", "dp-A1B2C3D4E5F6", "dp-a1b2c3d4e5f", "vd-a1b2c3d4e5f6", "dp-a1b2c3d4e5f6x", "dp-g1b2c3d4e5f6"])
    func helloWithMalformedDeviceIdGetsErrorNoHelloAck(_ deviceId: String) throws {
        var session = usbSession()
        _ = session.start(now: .zero)
        let actions = session.receive(encoded(envelope(seq: 1, .hello(hello(deviceId)))), now: .zero)
        let reply = try #require(sent(actions).first)
        #expect(reply.error.code == .unexpectedMessage)
        #expect(!actions.contains { if case .established = $0 { true } else { false } })
        #expect(session.hello == nil)
    }

    @Test func anyDecodableEnvelopeCountsAsLife() {
        var session = usbSession()
        _ = session.start(now: .zero)
        _ = session.receive(encoded(envelope(seq: 1, .hello(hello(version: 99)))), now: .zero)
        // Not allowed on a version mismatch, so answered with Error, but it is a decodable Envelope.
        _ = session.receive(encoded(envelope(seq: 2, .keyEvent(DPKeyEvent()))), now: .seconds(10))
        #expect(!session.tick(now: .seconds(24)).contains(.close(.idle)))
        #expect(session.tick(now: .seconds(25)).contains(.close(.idle)))
    }

    @Test func cannotSendBeforeHello() {
        var session = usbSession()
        _ = session.start(now: .zero)
        #expect(throws: LinkError.notConnected) { try session.outgoing(.ping(DPPing())) }
    }

    @Test func longNamesAreCutToWhatADeckCanDecode() throws {
        let long = String(repeating: "ü", count: 40)  // 80 bytes
        var session = SessionMachine(opening: .deckSendsHello,
                                     identity: HostIdentity(hostId: "h", hostName: long, appVersion: long), now: .zero)
        let ack = try #require(sent(session.receive(encoded(envelope(seq: 1, .hello(hello()))), now: .zero)).first).helloAck
        #expect(ack.hostName == String(repeating: "ü", count: 31))
        #expect(ack.appVersion == String(repeating: "ü", count: 11))
        #expect("short".limited(toUTF8Bytes: 63) == "short")
    }
}
