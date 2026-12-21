import DeckPultLink
import DeckPultProtocol
import Foundation
import SwiftProtobuf
import os

/// `tests/link-vectors.json` (docs/LINK.md golden examples).
struct LinkVectors: Decodable {
    struct Frame: Decodable {
        var name: String
        var payload: String
        var frame: String
    }
    struct Stream: Decodable {
        var bytes: String
        var envelopes: [String]
    }
    struct USB: Decodable {
        var frames: [Frame]
        var stream: Stream
    }
    struct Packet: Decodable {
        var counter: UInt64
        var envelope: String
        var packet: String
    }
    struct Wifi: Decodable {
        var deviceId: String
        var linkKey: String
        var nonceDeck: String
        var nonceHost: String
        var deckHello: String
        var hostHello: String
        var keyDeckToHost: String
        var keyHostToDeck: String
        var deckToHost: [Packet]
        var hostToDeck: [Packet]
    }
    var usb: USB
    var wifi: Wifi

    static let root = URL(filePath: #filePath)
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

    static let shared: LinkVectors = {
        let url = root.appending(path: "tests/link-vectors.json")
        return try! JSONDecoder().decode(LinkVectors.self, from: Data(contentsOf: url))
    }()

    static func fixture(_ name: String) -> Data {
        try! Data(contentsOf: root.appending(path: "tests/protocol-fixtures/pb/\(name).pb"))
    }
}

extension Data {
    init(hex: String) {
        var bytes: [UInt8] = []
        var index = hex.startIndex
        while index < hex.endIndex {
            let next = hex.index(index, offsetBy: 2)
            bytes.append(UInt8(hex[index..<next], radix: 16)!)
            index = next
        }
        self.init(bytes)
    }

    var hex: String { map { String(format: "%02x", $0) }.joined() }
}

let testIdentity = HostIdentity(hostId: "3f2b8c1e-5d47-4a90-9c6e-1b7a2d8e4f05", hostName: "Test Mac", appVersion: "0.0.0-test")

func hello(_ deviceId: String = "dp-a1b2c3d4e5f6", version: UInt32 = DeckPultProtocol.version,
           transport: DPTransport = .usb) -> DPHello {
    .with {
        $0.protocolVersion = version
        $0.firmwareVersion = "0.1.0"
        $0.deviceID = deviceId
        $0.boardID = "esp32-2424s012"
        $0.transport = transport
    }
}

func envelope(seq: UInt32, ack: UInt32 = 0, _ body: DPEnvelope.OneOf_Body) -> DPEnvelope {
    .with {
        $0.seq = seq
        $0.ack = ack
        $0.body = body
    }
}

func encoded(_ envelope: DPEnvelope) -> Data {
    try! envelope.serializedData()
}

/// A transport that records what the registry sends and lets the test inject events.
final class FakeChannel: LinkChannel, @unchecked Sendable {
    let kind: LinkKind
    let name: String
    let events: AsyncStream<ChannelEvent>
    private let continuation: AsyncStream<ChannelEvent>.Continuation
    private let state = OSAllocatedUnfairLock(initialState: (sent: [Data](), closed: CloseReason?.none))

    init(_ kind: LinkKind, name: String = "fake") {
        self.kind = kind
        self.name = name
        (events, continuation) = AsyncStream.makeStream(of: ChannelEvent.self)
    }

    func send(_ envelope: Data) { state.withLock { $0.sent.append(envelope) } }
    func close(_ reason: CloseReason) {
        state.withLock { if $0.closed == nil { $0.closed = reason } }
        continuation.finish()
    }

    var sent: [DPEnvelope] { state.withLock { $0.sent }.map { try! DPEnvelope(serializedBytes: $0) } }
    var closedReason: CloseReason? { state.withLock { $0.closed } }
    func clearSent() { state.withLock { $0.sent.removeAll() } }
}

/// Polls until a condition holds (for asynchronous end-to-end tests), failing after a timeout.
@MainActor
func eventually(timeout: Duration = .seconds(30), _ condition: @MainActor () -> Bool) async -> Bool {
    let deadline = ContinuousClock.now + timeout
    while ContinuousClock.now < deadline {
        if condition() { return true }
        try? await Task.sleep(for: .milliseconds(10))
    }
    return condition()
}
