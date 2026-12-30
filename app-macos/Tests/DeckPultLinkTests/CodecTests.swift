import CryptoKit
import Foundation
import Testing

@testable import DeckPultLink

@Suite struct SerialFrameTests {
    static let frames = LinkVectors.shared.usb.frames

    @Test(arguments: frames.map(\.name))
    func encodesGoldenFrame(_ name: String) throws {
        let vector = try #require(Self.frames.first { $0.name == name })
        #expect(SerialFrame.encode(Data(hex: vector.payload)).hex == vector.frame)
    }

    @Test(arguments: frames.map(\.name))
    func decodesGoldenFrame(_ name: String) throws {
        let vector = try #require(Self.frames.first { $0.name == name })
        var decoder = SerialFrameDecoder()
        #expect(decoder.feed(Data(hex: vector.frame)) == [.envelope(Data(hex: vector.payload))])
        #expect(decoder.buffered == 0)
    }

    @Test func goldenStreamYieldsEnvelopesAndLog() {
        let stream = LinkVectors.shared.usb.stream
        var decoder = SerialFrameDecoder()
        let outputs = decoder.feed(Data(hex: stream.bytes))
        let envelopes = outputs.compactMap { if case .envelope(let data) = $0 { data.hex } else { nil } }
        #expect(envelopes == stream.envelopes)
        let log = outputs.compactMap { if case .log(let data) = $0 { String(decoding: data, as: UTF8.self) } else { nil } }
        #expect(log.contains("boot log line\n"))
        #expect(log.contains("log between frames\n"))
    }

    @Test func goldenStreamByteByByte() {
        let stream = LinkVectors.shared.usb.stream
        var decoder = SerialFrameDecoder()
        var envelopes: [String] = []
        for byte in Data(hex: stream.bytes) {
            for case .envelope(let data) in decoder.feed([byte]) { envelopes.append(data.hex) }
        }
        #expect(envelopes == stream.envelopes)
    }

    @Test func garbageIsLogTextNotEnvelopes() {
        var decoder = SerialFrameDecoder()
        var garbage = SystemRandomNumberGenerator()
        var outputs: [SerialFrameDecoder.Output] = []
        for _ in 0..<200 {
            let chunk = (0..<97).map { _ in UInt8.random(in: 0...255, using: &garbage) }
            outputs += decoder.feed(chunk)
        }
        // Random pieces could in theory pass COBS and CRC; with 2^-32 per piece this never happens in practice.
        #expect(!outputs.contains { if case .envelope = $0 { true } else { false } })
    }

    @Test func badCRCIsLog() {
        var frame = [UInt8](SerialFrame.encode(LinkVectors.fixture("ping")))
        frame[frame.count - 3] ^= 0x01
        var decoder = SerialFrameDecoder()
        let outputs = decoder.feed(frame)
        #expect(outputs.count == 1)
        #expect(outputs.allSatisfy { if case .log = $0 { true } else { false } })
    }

    @Test func truncatedFrameIsLogAndNextFrameStillDecodes() {
        let ping = LinkVectors.fixture("ping")
        let frame = SerialFrame.encode(ping)
        var decoder = SerialFrameDecoder()
        let outputs = decoder.feed(frame.prefix(frame.count - 4) + frame)
        #expect(outputs.filter { if case .envelope = $0 { true } else { false } } == [.envelope(ping)])
    }

    @Test func oversizedFrameIsDroppedWithoutBuffering() {
        // A valid-looking frame for an envelope one byte longer than allowed.
        let tooLong = Data(repeating: 0x41, count: LinkLimits.maxEnvelopeSize + 1)
        let frame = SerialFrame.encode(tooLong)
        var decoder = SerialFrameDecoder()
        var outputs: [SerialFrameDecoder.Output] = []
        var maxBuffered = 0
        for chunk in stride(from: 0, to: frame.count, by: 1000) {
            outputs += decoder.feed(frame[chunk..<min(chunk + 1000, frame.count)])
            maxBuffered = max(maxBuffered, decoder.buffered)
        }
        #expect(!outputs.contains { if case .envelope = $0 { true } else { false } })
        #expect(maxBuffered <= SerialFrameDecoder.capacity)

        // The largest allowed envelope still passes.
        let largest = Data(repeating: 0x41, count: LinkLimits.maxEnvelopeSize)
        var fresh = SerialFrameDecoder()
        #expect(fresh.feed(SerialFrame.encode(largest)) == [.envelope(largest)])
    }

    @Test func endlessTextWithoutZeroStaysBounded() {
        var decoder = SerialFrameDecoder()
        let line = Data("I (1234) deck: hello\n".utf8)
        var logBytes = 0
        for _ in 0..<10_000 {
            for case .log(let data) in decoder.feed(line) { logBytes += data.count }
            #expect(decoder.buffered <= SerialFrameDecoder.capacity)
        }
        #expect(logBytes > 0)
    }

    @Test func cobsRejectsBlockRunningPastTheEnd() {
        #expect(COBS.decode([0x05, 0x01]) == nil)
        #expect(COBS.decode([0x03, 0x11, 0x22]) == [0x11, 0x22])
    }

    @Test func crcMatchesZlib() {
        #expect(CRC32.checksum(Array("123456789".utf8)) == 0xCBF4_3926)
    }

    @Test func logLinesAreCleaned() {
        #expect(SerialChannel.lines(Data("a\r\nb\u{1b}[0m\n\n".utf8)) == ["a", "b[0m"])
    }
}

@Suite struct SecureChannelTests {
    let v = LinkVectors.shared.wifi

    @Test func parsesGoldenDeckHello() throws {
        let hello = try #require(WifiHandshake.parseDeckHello(Data(hex: v.deckHello)))
        #expect(hello.deviceId == v.deviceId)
        #expect(hello.nonce == Data(hex: v.nonceDeck))
        #expect(WifiHandshake.deckHello(deviceId: v.deviceId, nonce: Data(hex: v.nonceDeck)).hex == v.deckHello)
    }

    @Test func buildsGoldenHostHello() {
        #expect(WifiHandshake.hostHello(nonce: Data(hex: v.nonceHost)).hex == v.hostHello)
        #expect(WifiHandshake.parseHostHello(Data(hex: v.hostHello)) == Data(hex: v.nonceHost))
    }

    @Test func derivesGoldenKeys() {
        for (direction, expected) in [(WifiHandshake.Direction.deckToHost, v.keyDeckToHost), (.hostToDeck, v.keyHostToDeck)] {
            let key = WifiHandshake.key(linkKey: Data(hex: v.linkKey), deckNonce: Data(hex: v.nonceDeck),
                                        hostNonce: Data(hex: v.nonceHost), direction: direction, deviceId: v.deviceId)
            #expect(key.withUnsafeBytes { Data($0) }.hex == expected)
        }
    }

    private func hostChannel(key: String? = nil) -> SecureChannel {
        .host(linkKey: Data(hex: key ?? v.linkKey), deckNonce: Data(hex: v.nonceDeck),
              hostNonce: Data(hex: v.nonceHost), deviceId: v.deviceId)
    }

    @Test func sealsGoldenHostPackets() throws {
        var channel = hostChannel()
        for packet in v.hostToDeck {
            #expect(try channel.outgoing.seal(Data(hex: packet.envelope)).hex == packet.packet)
        }
    }

    @Test func opensGoldenDeckPackets() throws {
        var channel = hostChannel()
        for packet in v.deckToHost {
            #expect(try channel.incoming.open(Data(hex: packet.packet)).hex == packet.envelope)
        }
    }

    @Test func deckSideMirrorsGoldenPackets() throws {
        var deck = SecureChannel.deck(linkKey: Data(hex: v.linkKey), deckNonce: Data(hex: v.nonceDeck),
                                      hostNonce: Data(hex: v.nonceHost), deviceId: v.deviceId)
        for packet in v.deckToHost { #expect(try deck.outgoing.seal(Data(hex: packet.envelope)).hex == packet.packet) }
        for packet in v.hostToDeck { #expect(try deck.incoming.open(Data(hex: packet.packet)).hex == packet.envelope) }
    }

    @Test func wrongKeyFails() {
        var channel = hostChannel(key: String(repeating: "ab", count: 32))
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(Data(hex: v.deckToHost[0].packet)) }
    }

    @Test func replayFails() throws {
        var channel = hostChannel()
        let first = Data(hex: v.deckToHost[0].packet)
        _ = try channel.incoming.open(first)
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(first) }
    }

    @Test func reorderFails() {
        var channel = hostChannel()
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(Data(hex: v.deckToHost[1].packet)) }
        // The counter did not move: packet 0 still opens.
        #expect(throws: Never.self) { try channel.incoming.open(Data(hex: v.deckToHost[0].packet)) }
    }

    @Test func truncatedOrTamperedPacketFails() {
        var channel = hostChannel()
        let packet = Data(hex: v.deckToHost[0].packet)
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(packet.dropLast()) }
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(packet.prefix(15)) }
        var flipped = [UInt8](packet)
        flipped[3] ^= 0x80
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(Data(flipped)) }
    }

    @Test func oversizedPacketIsRefused() {
        var channel = hostChannel()
        #expect(throws: PacketCipher.Failure.invalid) {
            try channel.incoming.open(Data(count: LinkLimits.maxWifiPacket + 1))
        }
        #expect(throws: PacketCipher.Failure.tooLarge) {
            try channel.outgoing.seal(Data(count: LinkLimits.maxEnvelopeSize + 1))
        }
    }

    @Test func otherDeviceIdDerivesOtherKeys() throws {
        var channel = SecureChannel.host(linkKey: Data(hex: v.linkKey), deckNonce: Data(hex: v.nonceDeck),
                                         hostNonce: Data(hex: v.nonceHost), deviceId: "dp-000000000000")
        #expect(throws: PacketCipher.Failure.invalid) { try channel.incoming.open(Data(hex: v.deckToHost[0].packet)) }
    }

    @Test func malformedDeckHellosAreRejected() {
        let good = [UInt8](Data(hex: v.deckHello))
        #expect(WifiHandshake.parseDeckHello(Data(good.dropLast())) == nil)
        #expect(WifiHandshake.parseDeckHello(Data(good + [0])) == nil)
        #expect(WifiHandshake.parseDeckHello(Data([0x44, 0x50, 0x57, 0x32] + good.dropFirst(4))) == nil)
        var zeroLength = good
        zeroLength[4] = 0
        #expect(WifiHandshake.parseDeckHello(Data(zeroLength)) == nil)
        #expect(WifiHandshake.parseDeckHello(Data()) == nil)
    }
}

@Suite struct WebSocketCodecTests {
    private func request(path: String = "/deck", extra: String = "") -> Data {
        Data(("GET \(path) HTTP/1.1\r\nHost: 192.168.1.2:47800\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            + "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\(extra)\r\n").utf8)
    }

    @Test func acceptValueMatchesRFC6455() {
        #expect(WebSocketUpgrade.acceptValue(for: "dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")
    }

    @Test func acceptsDeckRequest() throws {
        let data = request() + Data([0x82, 0x80])
        guard case .accept(let response, let consumed) = WebSocketUpgrade.evaluate(data) else {
            Issue.record("not accepted")
            return
        }
        #expect(consumed == data.count - 2)
        #expect(String(decoding: response, as: UTF8.self).contains("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="))
    }

    @Test func refusesOrigin() {
        #expect(WebSocketUpgrade.evaluate(request(extra: "Origin: http://evil.example\r\n")) == .reject(.origin))
        #expect(WebSocketUpgrade.evaluate(request(extra: "origin: null\r\n")) == .reject(.origin))
        #expect(WebSocketUpgrade.evaluate(request(extra: "Sec-WebSocket-Origin: x\r\n")) == .reject(.origin))
    }

    @Test func letsOnlyItsOwnPageConnect() {
        func result(_ origin: String, host: String = "192.168.1.2:47800") -> WebSocketUpgrade.Result {
            let text = String(decoding: request(extra: "Origin: \(origin)\r\n"), as: UTF8.self)
            return WebSocketUpgrade.evaluate(Data(text.replacingOccurrences(of: "192.168.1.2:47800", with: host).utf8), webDeck: true)
        }
        for host in ["192.168.1.2:47800", "Mac-mini.local:47800", "localhost:47800"] {
            guard case .accept = result("http://\(host.lowercased())", host: host) else {
                Issue.record("\(host) refused")
                continue
            }
        }
        for origin in ["http://evil.example", "null", "https://192.168.1.2:47800", "http://192.168.1.2", "http://192.168.1.2:80"] {
            #expect(result(origin) == .reject(.origin))
        }
        // A web site whose name leads to this computer (DNS rebinding).
        for host in ["evil.example:47800", "192.168.1.2.evil.example", ".local", "1.2.3", "1.2.3.400"] {
            #expect(result("http://\(host)", host: host) == .reject(.origin))
        }
    }

    @Test func servesThePageOnlyWithAWebDeck() {
        func get(_ path: String, host: String = "Mac-mini.local:47800") -> Data {
            Data("GET \(path) HTTP/1.1\r\nHost: \(host)\r\n\r\n".utf8)
        }
        #expect(WebSocketUpgrade.evaluate(get("/a.js"), webDeck: true) == .page(path: "/a.js"))
        #expect(WebSocketUpgrade.evaluate(get("/a.js")) == .reject(.wrongPath))
        #expect(WebSocketUpgrade.evaluate(get("/", host: "evil.example"), webDeck: true) == .reject(.badRequest))
        #expect(WebSocketUpgrade.evaluate(get("/deck"), webDeck: true) == .reject(.badRequest))
    }

    @Test(arguments: ["/", "/deck/", "/deck?x=1", "/Deck", "/other", "http://host/deck"])
    func refusesOtherPaths(_ path: String) {
        #expect(WebSocketUpgrade.evaluate(request(path: path)) == .reject(.wrongPath))
    }

    @Test func waitsForCompleteRequestAndRefusesHugeOnes() {
        #expect(WebSocketUpgrade.evaluate(request().dropLast(2)) == .incomplete)
        let huge = Data("GET /deck HTTP/1.1\r\nX: \(String(repeating: "a", count: 9000))".utf8)
        #expect(WebSocketUpgrade.evaluate(huge) == .reject(.badRequest))
    }

    @Test func refusesNonWebSocketRequests() {
        let plain = Data("GET /deck HTTP/1.1\r\nHost: x\r\n\r\n".utf8)
        #expect(WebSocketUpgrade.evaluate(plain) == .reject(.badRequest))
        let post = Data(String(decoding: request(), as: UTF8.self).replacingOccurrences(of: "GET", with: "POST").utf8)
        #expect(WebSocketUpgrade.evaluate(post) == .reject(.badRequest))
    }

    private let mask: [UInt8] = [0x11, 0x22, 0x33, 0x44]

    @Test func parsesMaskedFramesOfAllLengthForms() throws {
        for size in [0, 1, 125, 126, 127, LinkLimits.maxWifiPacket, 65_535, 65_536] {
            let payload = Data((0..<size).map { UInt8(truncatingIfNeeded: $0) })
            var parser = WebSocketFrameParser(maxMessageSize: max(size, LinkLimits.maxWifiPacket))
            let frame = WebSocketFrame.frame(opcode: 0x2, payload, mask: mask)
            #expect(try parser.feed(frame) == [.binary(payload)])
        }
    }

    @Test func joinsFragmentsAndAnswersControlFrames() throws {
        var parser = WebSocketFrameParser(maxMessageSize: 100)
        var first = WebSocketFrame.frame(opcode: 0x2, Data([1, 2]), mask: mask)
        first[0] &= 0x7F  // not final
        var middle = WebSocketFrame.frame(opcode: 0x0, Data([3]), mask: mask)
        middle[0] &= 0x7F
        let ping = WebSocketFrame.frame(opcode: 0x9, Data([9]), mask: mask)
        let last = WebSocketFrame.frame(opcode: 0x0, Data([4]), mask: mask)
        #expect(try parser.feed(first + middle + ping + last) == [.ping(Data([9])), .binary(Data([1, 2, 3, 4]))])
    }

    @Test func refusesOversizedMessageFromItsHeader() {
        var parser = WebSocketFrameParser(maxMessageSize: LinkLimits.maxWifiPacket)
        // Only the header of a 1 GB frame: refused before any payload arrives.
        let header = Data([0x82, 0xFF, 0, 0, 0, 0, 0x40, 0, 0, 0]) + Data(mask)
        #expect(throws: WebSocketFrameParser.Failure.tooLarge) { try parser.feed(header) }

        var fragmented = WebSocketFrameParser(maxMessageSize: 10)
        var first = WebSocketFrame.frame(opcode: 0x2, Data(count: 8), mask: mask)
        first[0] &= 0x7F
        let second = WebSocketFrame.frame(opcode: 0x0, Data(count: 3), mask: mask)
        #expect(throws: WebSocketFrameParser.Failure.tooLarge) { try fragmented.feed(first + second) }
    }

    @Test func refusesUnmaskedFrames() {
        var parser = WebSocketFrameParser(maxMessageSize: 100)
        #expect(throws: WebSocketFrameParser.Failure.unmasked) { try parser.feed(WebSocketFrame.binary(Data([1]))) }
    }

    @Test func waitsForPartialFrames() throws {
        var parser = WebSocketFrameParser(maxMessageSize: 100)
        let frame = WebSocketFrame.frame(opcode: 0x2, Data([1, 2, 3]), mask: mask)
        #expect(try parser.feed(frame.prefix(5)) == [])
        #expect(try parser.feed(frame.dropFirst(5)) == [.binary(Data([1, 2, 3]))])
    }
}

@Suite struct HostAddressTests {
    typealias C = HostAddress.Candidate

    @Test func prefersDefaultRouteInterface() {
        let list = [C(interface: "en0", address: "192.168.1.20"), C(interface: "en5", address: "10.0.0.4")]
        #expect(HostAddress.pick(list, defaultRouteInterface: "en5") == "10.0.0.4")
        #expect(HostAddress.pick(list, defaultRouteInterface: "en0") == "192.168.1.20")
    }

    @Test func skipsTunnelsLinkLocalAndBridges() {
        let list = [
            C(interface: "utun3", address: "10.8.0.2"), C(interface: "bridge100", address: "192.168.64.1"),
            C(interface: "en0", address: "169.254.10.1"), C(interface: "en1", address: "192.168.0.7"),
        ]
        #expect(HostAddress.pick(list, defaultRouteInterface: "utun3") == "192.168.0.7")
        #expect(HostAddress.pick([C(interface: "utun0", address: "10.0.0.1")], defaultRouteInterface: nil) == nil)
    }

    @Test func prefersPrivateAddresses() {
        let list = [C(interface: "en0", address: "203.0.113.5"), C(interface: "en1", address: "172.20.1.3")]
        #expect(HostAddress.pick(list, defaultRouteInterface: nil) == "172.20.1.3")
    }
}
