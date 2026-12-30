import DeckPultProtocol
import Foundation
import SwiftProtobuf

/// Session timing from docs/LINK.md. Tests may shorten it.
public struct SessionTimings: Sendable, Equatable {
    /// USB opening: the host repeats `Ping` with seq 1 this often until `Hello` arrives.
    public var openingPingInterval: Duration
    /// A link without a valid `Hello` this long after it opened is closed.
    public var helloTimeout: Duration
    /// The host sends `Ping` this often on an established link.
    public var pingInterval: Duration
    /// A link on which nothing valid arrived for this long is dropped.
    public var idleTimeout: Duration

    public init(openingPingInterval: Duration, helloTimeout: Duration, pingInterval: Duration, idleTimeout: Duration) {
        self.openingPingInterval = openingPingInterval
        self.helloTimeout = helloTimeout
        self.pingInterval = pingInterval
        self.idleTimeout = idleTimeout
    }

    public static let standard = SessionTimings(
        openingPingInterval: .seconds(1), helloTimeout: .seconds(5), pingInterval: .seconds(5), idleTimeout: .seconds(15))
}

/// Who speaks first on a new link.
public enum SessionOpening: Sendable, Equatable {
    /// USB: the host sends `Ping` with seq 1 once per interval until the deck answers with `Hello`.
    case hostPings
    /// Wi-Fi: the deck sends `Hello` first.
    case deckSendsHello
}

/// What the host tells decks about itself in `HelloAck`.
public struct HostIdentity: Sendable, Equatable {
    public var hostId: String
    public var hostName: String
    public var appVersion: String

    public init(hostId: String, hostName: String, appVersion: String) {
        self.hostId = hostId
        self.hostName = hostName
        self.appVersion = appVersion
    }
}

/// Errors when the app wants to send something.
public enum LinkError: Error, Sendable, Equatable {
    /// No live link to that deck (or none of the allowed kinds).
    case notConnected
    /// The deck runs another protocol version; only what `allowedOnMismatch` says may be sent.
    case firmwareMismatch
    /// The encoded envelope is longer than `LinkLimits.maxEnvelopeSize`.
    case tooLarge
    /// The deck's best link is no longer the one a transfer started on (`DeviceRegistry.sendTracked(on:)`).
    case linkChanged
}

/// The host side of one link's session (docs/LINK.md, "Session"), the same for every transport.
///
/// Pure state machine: no I/O and no timers. Feed it received envelopes and the time, carry out the actions it returns.
public struct SessionMachine: Sendable {
    public enum Action: Sendable, Equatable {
        /// Encode and send this envelope.
        case send(DPEnvelope)
        /// The deck said `Hello`; the link now belongs to that device.
        case established(DPHello)
        /// A message for the app (anything after `HelloAck` that the session does not handle itself).
        case deliver(DPEnvelope)
        /// End the link.
        case close(CloseReason)
    }

    public enum Phase: Sendable, Equatable {
        case opening
        case established(hello: DPHello, compatible: Bool)
        case closed(CloseReason)
    }

    public private(set) var phase: Phase = .opening
    public let opening: SessionOpening

    private let identity: HostIdentity
    private let timings: SessionTimings
    private let protocolVersion: UInt32
    private var nextSeq: UInt32 = 1
    private var lastReceivedSeq: UInt32 = 0
    private var openedAt: Duration
    private var lastValidAt: Duration
    private var lastPingAt: Duration = .zero

    public init(
        opening: SessionOpening, identity: HostIdentity, timings: SessionTimings = .standard,
        protocolVersion: UInt32 = DeckPultProtocol.version, now: Duration
    ) {
        self.opening = opening
        self.identity = identity
        self.timings = timings
        self.protocolVersion = protocolVersion
        self.openedAt = now
        self.lastValidAt = now
    }

    public var hello: DPHello? {
        if case .established(let hello, _) = phase { hello } else { nil }
    }

    public var isCompatible: Bool {
        if case .established(_, let compatible) = phase { compatible } else { false }
    }

    /// Call once when the link opened.
    public mutating func start(now: Duration) -> [Action] {
        openedAt = now
        lastValidAt = now
        guard opening == .hostPings else { return [] }
        lastPingAt = now
        return [.send(openingPing(now: now))]
    }

    /// Call for every envelope the transport delivered.
    public mutating func receive(_ bytes: Data, now: Duration) -> [Action] {
        guard !isClosed else { return [] }
        guard bytes.count <= LinkLimits.maxEnvelopeSize, let envelope = try? DPEnvelope(serializedBytes: bytes) else {
            return [.send(error(.unexpectedMessage, "cannot decode Envelope", inReplyTo: 0))]
        }
        // Every decodable envelope counts as life (docs/LINK.md, Session rule 3), even one that is answered with Error.
        accept(envelope, now: now)
        guard let body = envelope.body else {
            return [.send(error(.unexpectedMessage, "empty Envelope", inReplyTo: envelope.seq))]
        }

        switch phase {
        case .closed:
            return []

        case .opening:
            switch body {
            case .hello(let hello):
                guard Self.isValidDeviceId(hello.deviceID) else {
                    return [.send(error(.unexpectedMessage, "malformed device_id", inReplyTo: envelope.seq))]
                }
                let compatible = hello.protocolVersion == protocolVersion
                phase = .established(hello: hello, compatible: compatible)
                lastPingAt = now
                return [.established(hello), .send(make(.helloAck(helloAck())))]
            case .ping(let ping):
                return [.send(make(.pong(.with { $0.timestampMs = ping.timestampMs })))]
            case .pong, .helloAck, .error:
                return []
            default:
                return [.send(error(.unexpectedMessage, "not allowed before HelloAck", inReplyTo: envelope.seq))]
            }

        case .established(let current, let compatible):
            switch body {
            case .hello(let hello):
                // On USB a deck answers every Ping with seq 1 with Hello, so late answers to the opening pings may
                // still arrive. The same deck again is harmless; another device on this link is not.
                guard hello.deviceID == current.deviceID else {
                    phase = .closed(.protocolViolation)
                    return [.close(.protocolViolation)]
                }
                return []
            case .ping(let ping):
                return [.send(make(.pong(.with { $0.timestampMs = ping.timestampMs })))]
            case .helloAck:
                return []
            case .pong, .error:
                // Pong is delivered for its `ack`: it confirms a large message (docs/LINK.md, Session rule 7).
                return [.deliver(envelope)]
            default:
                guard compatible || Self.allowedOnMismatch(body) else {
                    return [.send(error(.unexpectedMessage, "protocol version mismatch", inReplyTo: envelope.seq))]
                }
                return [.deliver(envelope)]
            }
        }
    }

    /// Call regularly (at the latest at `nextDeadline`).
    public mutating func tick(now: Duration) -> [Action] {
        switch phase {
        case .closed:
            return []
        case .opening:
            if now - openedAt >= timings.helloTimeout {
                phase = .closed(.noHello)
                return [.close(.noHello)]
            }
            guard opening == .hostPings, now - lastPingAt >= timings.openingPingInterval else { return [] }
            lastPingAt = now
            return [.send(openingPing(now: now))]
        case .established:
            if now - lastValidAt >= timings.idleTimeout {
                phase = .closed(.idle)
                return [.close(.idle)]
            }
            guard now - lastPingAt >= timings.pingInterval else { return [] }
            lastPingAt = now
            return [.send(make(.ping(.with { $0.timestampMs = Self.milliseconds(now) })))]
        }
    }

    /// The latest time at which `tick` must be called next.
    public var nextDeadline: Duration? {
        switch phase {
        case .closed:
            nil
        case .opening:
            opening == .hostPings
                ? min(openedAt + timings.helloTimeout, lastPingAt + timings.openingPingInterval)
                : openedAt + timings.helloTimeout
        case .established:
            min(lastValidAt + timings.idleTimeout, lastPingAt + timings.pingInterval)
        }
    }

    /// Builds an envelope the app wants to send (numbering it). Rejects what this link may not carry.
    public mutating func outgoing(_ body: DPEnvelope.OneOf_Body) throws(LinkError) -> DPEnvelope {
        guard case .established(_, let compatible) = phase else { throw .notConnected }
        if !compatible, !Self.allowedOnMismatch(body) { throw .firmwareMismatch }
        return make(body)
    }

    /// Marks the session closed (the transport went away).
    public mutating func markClosed(_ reason: CloseReason) {
        if !isClosed { phase = .closed(reason) }
    }

    public var isClosed: Bool {
        if case .closed = phase { true } else { false }
    }

    /// `dp-` and the chip's MAC as 12 lowercase hex digits (docs/LINK.md).
    public static func isValidDeviceId(_ id: String) -> Bool {
        let bytes = Array(id.utf8)
        guard bytes.count == 15, bytes.starts(with: Array("dp-".utf8)) else { return false }
        return bytes.dropFirst(3).allSatisfy { (0x30...0x39).contains($0) || (0x61...0x66).contains($0) }
    }

    /// docs/LINK.md, Session rule 2: the only messages valid before `HelloAck`.
    public static func allowedBeforeHelloAck(_ body: DPEnvelope.OneOf_Body) -> Bool {
        switch body {
        case .hello, .helloAck, .ping, .pong, .error: true
        default: false
        }
    }

    /// On a version mismatch the update that ends it is allowed too (docs/FIRMWARE-UPDATE.md).
    public static func allowedOnMismatch(_ body: DPEnvelope.OneOf_Body) -> Bool {
        switch body {
        case .firmwareBegin, .firmwareChunk, .firmwareFinish, .firmwareStatus: true
        default: allowedBeforeHelloAck(body)
        }
    }

    // MARK: - Helpers

    private mutating func accept(_ envelope: DPEnvelope, now: Duration) {
        lastReceivedSeq = envelope.seq
        lastValidAt = now
    }

    /// The USB opening ping always carries seq 1: the deck (re)starts its session on it.
    private func openingPing(now: Duration) -> DPEnvelope {
        DPEnvelope.with {
            $0.seq = 1
            $0.ack = lastReceivedSeq
            $0.ping = .with { $0.timestampMs = Self.milliseconds(now) }
        }
    }

    private mutating func make(_ body: DPEnvelope.OneOf_Body) -> DPEnvelope {
        // On USB seq 1 was used by the opening pings, so the first message after them is seq 2.
        if opening == .hostPings, nextSeq == 1 { nextSeq = 2 }
        let envelope = DPEnvelope.with {
            $0.seq = nextSeq
            $0.ack = lastReceivedSeq
            $0.body = body
        }
        nextSeq &+= 1
        return envelope
    }

    private mutating func error(_ code: DPErrorCode, _ message: String, inReplyTo: UInt32) -> DPEnvelope {
        make(.error(.with {
            $0.code = code
            $0.message = message
            $0.inReplyTo = inReplyTo
        }))
    }

    private func helloAck() -> DPHelloAck {
        .with {
            $0.protocolVersion = protocolVersion
            // A deck cannot decode longer fields (proto/deckpult.options).
            $0.hostName = identity.hostName.limited(toUTF8Bytes: 63)
            $0.appVersion = identity.appVersion.limited(toUTF8Bytes: 23)
            $0.firmwareUpdateAvailable = false
            $0.hostID = identity.hostId
        }
    }

    static func milliseconds(_ duration: Duration) -> UInt64 {
        let (seconds, attoseconds) = duration.components
        return UInt64(max(0, seconds)) * 1000 + UInt64(max(0, attoseconds) / 1_000_000_000_000_000)
    }
}

extension String {
    /// The longest prefix of whole characters that fits into `limit` bytes of UTF-8.
    func limited(toUTF8Bytes limit: Int) -> String {
        guard utf8.count > limit else { return self }
        var result = ""
        var size = 0
        for character in self {
            size += character.utf8.count
            if size > limit { break }
            result.append(character)
        }
        return result
    }
}
